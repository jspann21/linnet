#include "native_wal_scan.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static unsigned bits(unsigned n){unsigned count=0;while(n){n&=n-1u;count++;}return count;}
static void digest(const uint8_t *p,uint8_t d[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,4096);ln_sha256_finish(&h,d);
}
static bool fail(struct ln_n58_wal_scan *s,unsigned error){
    s->error=error;s->result=LN_N58_WAL_SCAN_FAILED;s->active=false;return false;
}
bool ln_n58_wal_scan_begin(struct ln_n58_wal_scan *s,const struct ln_n58_wal_policy *p,uint32_t epoch){
    if(!separate(s,sizeof(*s),p,sizeof(*p))||((uintptr_t)s&7u)||!ln_n58_wal_policy_valid(p)||
       s->active||s->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=s->epoch)return false;
    *s=(struct ln_n58_wal_scan){.policy=*p,.epoch=epoch,.active=true};return true;
}
bool ln_n58_wal_scan_page(struct ln_n58_wal_scan *s,uint32_t epoch,unsigned unit,unsigned page,
    enum ln_n58_wal_page status,const uint8_t *wire){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    if(s->policy.units<7u||s->policy.units>LN_N58_WAL_UNITS||unit>=s->policy.units||page>=128u||
       s->next!=unit*128u+page)return fail(s,2);
    if(status==LN_N58_WAL_UNCERTAIN){s->unsafe_latched=true;return fail(s,3);}
    if(status<LN_N58_WAL_RAW_FF||status>LN_N58_WAL_UNREADABLE)return fail(s,1);
    bool decoded=status==LN_N58_WAL_PRISTINE||status==LN_N58_WAL_CORRECTED;
    if(decoded&&!separate(s,sizeof(*s),wire,4096))return fail(s,1);
    s->next++;
    if(status==LN_N58_WAL_RAW_FF)return true;
    s->high_water[unit]=page+1u;
    if(status==LN_N58_WAL_UNREADABLE){s->unreadable[unit>>5]|=1u<<(unit&31u);return true;}
    if(!decoded)return true;
    static const uint8_t magic[]={'L','N','N','4','W','L','S','1'};
    if(!equal(wire,magic,8))return true;
    if(ln_read_le32(wire+4092)!=ln_crc32(wire,4092)){
        s->damaged[unit>>5]|=1u<<(unit&31u);return true;
    }
    struct ln_n58_wal_lease lease;
    if(!ln_n58_wal_lease_decode(&s->policy,wire,&lease))return fail(s,4);
    /* BASE fragments occupy the unit prefix from row0. A lease cannot occupy
     * a page needed by its own implicit prefix, even before availability proof. */
    if(page<ln_n58_wal_snapshot_parts(lease.snapshot_bytes))return fail(s,4);
    unsigned member=3;
    for(unsigned n=0;n<3;n++)if(lease.members[n]==unit)member=n;
    if(member==3u)return fail(s,4);
    uint8_t sha[32];digest(wire,sha);
    unsigned identity=0;
    while(identity<s->count&&!equal(sha,s->identity[identity].sha256,32))identity++;
    if(identity==s->count){
        if(s->count>=s->policy.units)return fail(s,5);
        s->identity[identity]=(struct ln_n58_wal_identity){.lease=lease};
        for(unsigned n=0;n<32;n++)s->identity[identity].sha256[n]=sha[n];
        s->count++;
    }
    if(s->unit_identity[unit]&&s->unit_identity[unit]!=identity+1u)return fail(s,6);
    s->unit_identity[unit]=identity+1u;
    struct ln_n58_wal_identity *id=s->identity+identity;
    id->members|=1u<<member;
    if(status==LN_N58_WAL_PRISTINE){id->pristine|=1u<<member;id->location[member]=page+1u;}
    else if(!(id->pristine&(1u<<member)))id->location[member]=page+1u;
    if(lease.number>s->maximum_any)s->maximum_any=lease.number;
    return true;
}
bool ln_n58_wal_scan_finish(struct ln_n58_wal_scan *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    if(!ln_n58_wal_policy_valid(&s->policy)||s->next!=s->policy.units*128u||s->count>s->policy.units)return fail(s,2);
    unsigned selected=s->count;
    for(unsigned n=0;n<s->count;n++){
        const struct ln_n58_wal_identity *id=s->identity+n;
        if(bits(id->members)<2u)continue;
        if(selected==s->count||id->lease.number>s->identity[selected].lease.number)selected=n;
        else if(id->lease.number==s->identity[selected].lease.number)return fail(s,6);
    }
    if(!ln_n58_wal_unreadable_valid(&s->policy,selected<s->count?&s->identity[selected].lease:0,s->unreadable))return fail(s,7);
    if(selected<s->count){s->selected=s->identity[selected];s->result=LN_N58_WAL_SCAN_SELECTED;}
    else{
        bool consumed=false;for(unsigned n=0;n<s->policy.units;n++)if(s->high_water[n])consumed=true;
        s->result=consumed?LN_N58_WAL_SCAN_ORPHANS:LN_N58_WAL_SCAN_EMPTY;
    }
    s->active=false;s->complete=true;return true;
}
bool ln_n58_wal_scan_selected(const struct ln_n58_wal_scan *s,uint32_t epoch,uint8_t *out){
    if(!separate(s,sizeof(*s),out,4096)||((uintptr_t)s&7u)||!s->complete||s->active||s->error||
       s->unsafe_latched||s->epoch!=epoch||s->result!=LN_N58_WAL_SCAN_SELECTED||
       s->next!=s->policy.units*128u||!s->selected.members||(s->selected.members&~7u)||
       !(s->selected.members&(s->selected.members-1u))||
       (s->selected.pristine&~s->selected.members)||s->maximum_any<s->selected.lease.number||
       !ln_n58_wal_unreadable_valid(&s->policy,&s->selected.lease,s->unreadable))return false;
    uint8_t canonical[4096],sha[32];
    if(!ln_n58_wal_lease_encode(&s->policy,&s->selected.lease,canonical))return false;
    digest(canonical,sha);if(!equal(sha,s->selected.sha256,32))return false;
    for(unsigned n=0;n<4096;n++)out[n]=canonical[n];return true;
}
bool ln_n58_wal_scan_next_lease(const struct ln_n58_wal_scan *s,uint32_t epoch,uint64_t *out){
    if(!separate(s,sizeof(*s),out,sizeof(*out))||((uintptr_t)s&7u)||((uintptr_t)out&7u)||
       !s->complete||s->active||s->error||s->unsafe_latched||s->epoch!=epoch||
       !s->result||s->result==LN_N58_WAL_SCAN_FAILED||s->maximum_any>=UINT64_MAX-1u||
       !ln_n58_wal_unreadable_valid(&s->policy,s->result==LN_N58_WAL_SCAN_SELECTED?&s->selected.lease:0,s->unreadable))return false;
    *out=s->maximum_any+1u;return true;
}
