#include "native_wal_snapshot.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool fail(struct ln_n58_wal_snapshot *s,unsigned error){s->error=error;s->active=false;return false;}
static void digest(const uint8_t *p,unsigned n,uint8_t sha[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,sha);
}
bool ln_n58_wal_snapshot_begin(struct ln_n58_wal_snapshot *s,const struct ln_n58_wal_scan *h,
    uint32_t epoch,uint8_t *data,unsigned bytes){
    if(!separate(s,sizeof(*s),h,sizeof(*h))||!separate(s,sizeof(*s),data,bytes)||
       !separate(h,sizeof(*h),data,bytes)||(((uintptr_t)s|(uintptr_t)h)&7u)||
       s->active||s->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=s->epoch||
       !h->complete||h->active||h->error||h->unsafe_latched||h->epoch!=epoch||
       h->result!=LN_N58_WAL_SCAN_SELECTED||!h->selected.members||
       bytes!=h->selected.lease.snapshot_bytes)return false;
    uint8_t canonical[4096];
    if(!ln_n58_wal_scan_selected(h,epoch,canonical))return false;
    unsigned parts=ln_n58_wal_snapshot_parts(bytes);
    if(!parts)return false;
    *s=(struct ln_n58_wal_snapshot){.data=data,.epoch=epoch,.parts=parts,.active=true};
    /* Inputs were proved disjoint. Byte copies also avoid introducing a new
     * compiler memmove runtime into the bounded recovery image. */
    for(unsigned n=0;n<sizeof(s->policy);n++)((uint8_t *)&s->policy)[n]=((const uint8_t *)&h->policy)[n];
    for(unsigned n=0;n<sizeof(s->lease);n++)((uint8_t *)&s->lease)[n]=((const uint8_t *)&h->selected.lease)[n];
    for(unsigned n=0;n<32;n++)s->lease_sha256[n]=h->selected.sha256[n];
    return true;
}
bool ln_n58_wal_snapshot_next(const struct ln_n58_wal_snapshot *s,unsigned *unit,unsigned *page){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!separate(s,sizeof(*s),unit,sizeof(*unit))||
       !separate(s,sizeof(*s),page,sizeof(*page))||!separate(unit,sizeof(*unit),page,sizeof(*page))||
       ((uintptr_t)unit&3u)||((uintptr_t)page&3u)||!s->active||!s->parts||s->parts>64u||s->next>=3u*s->parts||
       !separate(s->data,s->lease.snapshot_bytes,unit,sizeof(*unit))||
       !separate(s->data,s->lease.snapshot_bytes,page,sizeof(*page)))return false;
    *unit=s->lease.members[s->next/s->parts];*page=s->next%s->parts;return true;
}
bool ln_n58_wal_snapshot_page(struct ln_n58_wal_snapshot *s,uint32_t epoch,unsigned unit,unsigned page,
    enum ln_n58_wal_page status,const uint8_t *wire,uint8_t *fragment){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    unsigned expected_unit,expected_page;
    if(!ln_n58_wal_snapshot_next(s,&expected_unit,&expected_page)||unit!=expected_unit||page!=expected_page)return fail(s,2);
    if(status==LN_N58_WAL_UNCERTAIN){s->unsafe_latched=true;return fail(s,3);}
    if(status<LN_N58_WAL_RAW_FF||status>LN_N58_WAL_UNREADABLE)return fail(s,1);
    unsigned member=s->next/s->parts,index=page;
    bool decoded=status==LN_N58_WAL_PRISTINE||status==LN_N58_WAL_CORRECTED;
    if(decoded){
        const void *v[]={s,s->data,wire,fragment};const unsigned sizes[]={sizeof(*s),s->lease.snapshot_bytes,4096,3932};
        for(unsigned a=0;a<4;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return fail(s,1);
    }
    s->next++;
    if(status==LN_N58_WAL_UNREADABLE){s->unreadable_mask|=1u<<member;return true;}
    if(!decoded)return true;
    unsigned count;
    if(!ln_n58_wal_snapshot_decode(&s->policy,s->lease.snapshot_bytes,s->lease.snapshot_sha256,index,wire,fragment,&count)){
        s->damaged_mask|=1u<<member;return true;
    }
    unsigned word=index>>5,bit=1u<<(index&31u),offset=index*3932u;
    if(s->union_parts[word]&bit){
        if(!ln_bytes_equal(s->data+offset,fragment,count))return fail(s,4);
    }else{
        for(unsigned n=0;n<count;n++)s->data[offset+n]=fragment[n];
        s->union_parts[word]|=bit;
    }
    s->parts_seen[member][word]|=bit;
    if(status==LN_N58_WAL_PRISTINE)s->pristine[member][word]|=bit;
    return true;
}
bool ln_n58_wal_snapshot_finish(struct ln_n58_wal_snapshot *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    if(!s->parts||s->parts>64u||s->parts!=ln_n58_wal_snapshot_parts(s->lease.snapshot_bytes)||
       s->next!=3u*s->parts)return fail(s,2);
    unsigned all[2]={0,0};
    for(unsigned n=0;n<s->parts;n++)all[n>>5]|=1u<<(n&31u);
    if(s->union_parts[0]!=all[0]||s->union_parts[1]!=all[1])return fail(s,5);
    uint8_t sha[32];digest(s->data,s->lease.snapshot_bytes,sha);
    if(!ln_bytes_equal(sha,s->lease.snapshot_sha256,32))return fail(s,6);
    for(unsigned n=0;n<3;n++){
        if(s->parts_seen[n][0]==all[0]&&s->parts_seen[n][1]==all[1])s->complete_mask|=1u<<n;
        if(s->pristine[n][0]==all[0]&&s->pristine[n][1]==all[1])s->pristine_mask|=1u<<n;
    }
    s->active=false;s->complete=true;return true;
}
