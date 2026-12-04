#include "native_wal_heads.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void copy(void *out,const void *in,unsigned n){
    uint8_t *d=out;const uint8_t *p=in;for(unsigned j=0;j<n;j++)d[j]=p[j];
}
static void digest(const uint8_t *p,unsigned n,uint8_t d[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,d);
}
static bool fail(struct ln_n58_wal_heads *s,unsigned error){s->error=error;s->active=false;return false;}
bool ln_n58_wal_heads_begin(struct ln_n58_wal_heads *s,const struct ln_n58_wal_scan *h,
    const struct ln_n58_wal_snapshot *b,uint32_t epoch,uint8_t *out){
    const void *v[]={s,h,b,out};const unsigned sizes[]={sizeof(*s),sizeof(*h),sizeof(*b),4096};
    for(unsigned a=0;a<4;a++)for(unsigned j=0;j<a;j++)if(!separate(v[a],sizes[a],v[j],sizes[j]))return false;
    if((((uintptr_t)s|(uintptr_t)h|(uintptr_t)b)&7u)||s->active||s->unsafe_latched||
       !epoch||epoch==UINT32_MAX||epoch<=s->epoch||!b->complete||b->active||b->error||b->unsafe_latched||
       b->epoch!=epoch||h->epoch!=epoch||!equal(b->lease_sha256,h->selected.sha256,32)||
       !equal(&b->policy,&h->policy,sizeof(b->policy)))return false;
    for(unsigned n=0;n<4;n++)if(!separate(v[n],sizes[n],b->data,b->lease.snapshot_bytes))return false;
    uint8_t canonical[4096],sha[32];
    if(!ln_n58_wal_scan_selected(h,epoch,canonical)||!ln_n58_wal_policy_valid(&b->policy)||
       !equal(&b->lease,&h->selected.lease,sizeof(b->lease))||
       b->parts!=ln_n58_wal_snapshot_parts(b->lease.snapshot_bytes)||b->next!=3u*b->parts)return false;
    digest(b->data,b->lease.snapshot_bytes,sha);if(!equal(sha,b->lease.snapshot_sha256,32))return false;
    *s=(struct ln_n58_wal_heads){.epoch=epoch,.wire=out,.active=true};
    copy(&s->policy,&h->policy,sizeof(s->policy));copy(&s->lease,&h->selected.lease,sizeof(s->lease));
    copy(s->lease_wire,canonical,4096);copy(s->lease_sha256,h->selected.sha256,32);
    copy(s->unreadable,h->unreadable,sizeof(s->unreadable));
    /* BASE reads may have discovered an additional inaccessible member. */
    for(unsigned n=0;n<3;n++)if(b->unreadable_mask&(1u<<n)){
        unsigned unit=s->lease.members[n];s->unreadable[unit>>5]|=1u<<(unit&31u);
    }
    return true;
}
bool ln_n58_wal_heads_page(struct ln_n58_wal_heads *s,uint32_t epoch,unsigned unit,unsigned page,
    enum ln_n58_wal_page status,const uint8_t *wire){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    unsigned member=s->next/128u;
    if(member>=3u||page>=128u||s->next%128u!=page||s->lease.members[member]!=unit)return fail(s,2);
    if(status==LN_N58_WAL_UNCERTAIN){s->unsafe_latched=true;return fail(s,3);}
    if(status<LN_N58_WAL_RAW_FF||status>LN_N58_WAL_UNREADABLE)return fail(s,1);
    bool decoded=status==LN_N58_WAL_PRISTINE||status==LN_N58_WAL_CORRECTED;
    if(decoded&&(!separate(s,sizeof(*s),wire,4096)||!separate(s->wire,4096,wire,4096)))return fail(s,1);
    s->next++;
    if(status==LN_N58_WAL_RAW_FF)return true;
    s->high_water[member]=page+1u;
    if(status==LN_N58_WAL_UNREADABLE){s->unreadable[unit>>5]|=1u<<(unit&31u);return true;}
    if(!decoded)return true;
    static const uint8_t magic[]={'L','N','N','4','W','H','D','1'};
    if(!equal(wire,magic,8))return true;
    if(ln_read_le32(wire+4092)!=ln_crc32(wire,4092)){
        s->damaged_mask|=1u<<member;return true;
    }
    /* A valid old/orphan head with another exact lease SHA cannot select this
     * lease's state. It is consumed space, never a counter or fallback. */
    if(!equal(wire+32,s->lease_sha256,32))return true;
    struct ln_n58_wal_head head;
    if(!ln_n58_wal_head_decode(&s->policy,s->lease_wire,wire,&head)||
       page<=ln_n58_wal_snapshot_parts(s->lease.snapshot_bytes))return fail(s,4);
    uint8_t sha[32];digest(wire,4096,sha);
    if(head.generation<s->selected.generation)return true;
    if(head.generation==s->selected.generation){
        if(!equal(sha,s->head_sha256,32))return fail(s,5);
    }else{
        s->selected=head;s->members=s->pristine=0;copy(s->head_sha256,sha,32);copy(s->wire,wire,4096);
    }
    s->members|=1u<<member;
    if(status==LN_N58_WAL_PRISTINE)s->pristine|=1u<<member;
    return true;
}
bool ln_n58_wal_heads_finish(struct ln_n58_wal_heads *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    if(s->next!=384u||!ln_n58_wal_policy_valid(&s->policy))return fail(s,2);
    if(!ln_n58_wal_unreadable_valid(&s->policy,&s->lease,s->unreadable))return fail(s,7);
    uint8_t sha[32];digest(s->lease_wire,4096,sha);if(!equal(sha,s->lease_sha256,32))return fail(s,6);
    if(s->selected.generation){
        digest(s->wire,4096,sha);if(!equal(sha,s->head_sha256,32))return fail(s,6);
    }
    s->active=false;s->complete=true;return true;
}
