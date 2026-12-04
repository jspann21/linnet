#include "initial_pool.h"
#include "volume_raw_source.h"
#include "volume_initial.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool fail(struct ln_n58_initial_pool *p,unsigned error,bool uncertain){
    struct ln_n58_wal_writer *w=p->writer;
    if(uncertain)p->unsafe_latched=w->unsafe_latched=w->source->unsafe_latched=true;
    p->active=p->complete=false;p->error=error;p->phase=LN_N58_INITIAL_POOL_FAILED;
    w->active=false;w->source->active=false;return false;
}
static bool observed(struct ln_n58_initial_pool *p,enum ln_n58_recovery_read_result r){
    struct ln_n58_wal_writer *w=p->writer;struct ln_n58_recovery_source *s=w->source;
    if(!w->active||!w->frozen||w->unsafe_latched||w->consumed_epoch!=p->epoch||
       s->epoch!=p->epoch||!s->active||s->unsafe_latched||r==LN_N58_RECOVERY_READ_UNCERTAIN)
        return fail(p,1,true);
    if(r!=LN_N58_RECOVERY_READ_IDLE)return fail(p,2,r!=LN_N58_RECOVERY_READ_FAILED);
    return true;
}
bool ln_n58_initial_pool_begin(struct ln_n58_initial_pool *p,struct ln_n58_wal_writer *w,
    const struct ln_n58_recovery_root_scan *h,const uint8_t *init,const uint8_t *map,unsigned bytes,uint8_t *raw){
    if(!span(p,sizeof(*p))||!span(w,sizeof(*w))||!span(h,sizeof(*h))||!span(w->source,sizeof(*w->source))||
       ((uintptr_t)p&3u)||p->active||p->unsafe_latched||p->epoch>=w->source->epoch||
       !separate(p,sizeof(*p),raw,4352))return false;
    const void *a[]={w,w->source,h,init,map};const unsigned n[]={sizeof(*w),sizeof(*w->source),sizeof(*h),4096,bytes};
    for(unsigned j=0;j<5;j++)if(!separate(p,sizeof(*p),a[j],n[j])||!separate(raw,4352,a[j],n[j]))return false;
    /* Preserve one attempted CLOSED copy plus one interrupted-copy repair row
     * in EVERY member before dissolving any lease. Cleanup cannot create boot
     * tail space, and must not strand an otherwise recoverable INITIAL mount. */
    for(unsigned j=0;j<3;j++)if(h->high_water[j]>h->capacity||h->free_pages[j]!=h->capacity-h->high_water[j]||
        h->free_pages[j]<2u)return false;
    unsigned units=ln_read_le32(init+60);
    if(!units||units>LN_N58_CONTEXT_INIT_UNITS||!ln_n58_volume_raw_writer_bind(w->source,w,h,init,map,bytes))return false;
    if(!ln_n58_volume_initial_pool_claim(w->source->epoch,&h->latest.state,init)){
        (void)ln_n58_volume_raw_writer_unbind(w);return false;
    }
    *p=(struct ln_n58_initial_pool){.writer=w,.init=init,.raw=raw,.epoch=w->source->epoch,
        .phase=LN_N58_INITIAL_POOL_INVENTORY,.units=units,.bytes=h->latest.state.physical_bytes,.active=true};
    w->consumed_epoch=p->epoch;w->active=true;w->source->active=true;return true;
}
bool ln_n58_initial_pool_step(struct ln_n58_initial_pool *p,uint32_t epoch){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u)||!p->active||p->epoch!=epoch)return false;
    struct ln_n58_wal_writer *w=p->writer;struct ln_n58_recovery_source *s=w->source;
    /* The binding rehashes retained Root/INIT/map and checks physical ownership
     * before every operation, even read-only preflight and final verification. */
    if(!observed(p,w->idle(s->context)))return false;
    if(p->phase==LN_N58_INITIAL_POOL_IDLE){
        p->active=false;p->complete=true;p->phase=LN_N58_INITIAL_POOL_DONE;
        w->active=false;s->active=false;return true;
    }
    if(p->phase==LN_N58_INITIAL_POOL_ERASE){
        while(p->next<p->units&&!(p->used[p->next>>5]&(1u<<(p->next&31u))))p->next++;
        if(p->next==p->units){p->next=p->pass=0;p->phase=LN_N58_INITIAL_POOL_VERIFY;return true;}
        const uint8_t *u=p->init+512u+8u*p->next;
        if(u[5]!=LN_N58_CONTEXT_METADATA)return fail(p,3,false);
        /* Consume the victim before sending a command, including failure. */
        p->next++;if(!observed(p,w->erase(s->context,u[4],ln_read_le16(u))))return false;
        p->erased++;return true;
    }
    if(p->phase!=LN_N58_INITIAL_POOL_INVENTORY&&p->phase!=LN_N58_INITIAL_POOL_VERIFY)return fail(p,3,false);
    if(p->next>=p->units*128u)return fail(p,3,false);
    unsigned unit=p->next/128u,page=p->next%128u;const uint8_t *u=p->init+512u+8u*unit;
    if(!observed(p,s->read(s->context,u[4],(uint32_t)ln_read_le16(u)*128u+page,p->raw,p->bytes)))return false;
    bool ff=true;for(unsigned n=0;n<p->bytes;n++)if(p->raw[n]!=255u){ff=false;break;}
    if(!ff){
        if(p->phase!=LN_N58_INITIAL_POOL_INVENTORY||u[5]!=LN_N58_CONTEXT_METADATA)return fail(p,4,false);
        p->used[unit>>5]|=1u<<(unit&31u);
    }
    p->next++;
    if(p->next==p->units*128u){
        p->next=0;
        if(p->phase==LN_N58_INITIAL_POOL_INVENTORY)p->phase=LN_N58_INITIAL_POOL_ERASE;
        else if(++p->pass==2u)p->phase=LN_N58_INITIAL_POOL_IDLE;
    }
    return true;
}
