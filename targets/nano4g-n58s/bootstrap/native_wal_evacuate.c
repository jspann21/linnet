#include "native_wal_evacuate.h"
#include "native_wal_media.h"
#include "media_page.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#define SOURCE 8u
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static unsigned members(const struct ln_n58_wal_data_unit *u){
    unsigned count=0;for(unsigned j=0;j<128;j++)if(u->committed[j>>3]&(1u<<(j&7u)))count++;return count;
}
static bool fail(struct ln_n58_wal_evacuate *e,unsigned error){
    e->error=error;e->active=e->complete=false;e->phase=LN_N58_WAL_PUBLISH_FAILED;
    e->live->writer->active=false;e->live->writer->source->active=false;return false;
}
static bool current(struct ln_n58_wal_evacuate *e){
    struct ln_n58_wal_publish *p=e->live;struct ln_n58_wal_writer *w=p->writer;
    if(p->complete&&!p->active&&!p->unsafe_latched&&p->mutation_started&&w->active&&w->frozen&&
       !w->unsafe_latched&&w->source->epoch==e->epoch&&w->source->active&&!w->source->unsafe_latched)return true;
    e->unsafe_latched=w->unsafe_latched=w->source->unsafe_latched=true;return false;
}
static bool observed(struct ln_n58_wal_evacuate *e,enum ln_n58_recovery_read_result status){
    if(!current(e))return fail(e,1);
    if(status==LN_N58_RECOVERY_READ_IDLE)return true;
    if(status!=LN_N58_RECOVERY_READ_FAILED){
        e->unsafe_latched=e->live->writer->unsafe_latched=e->live->writer->source->unsafe_latched=true;return fail(e,1);
    }
    return fail(e,2);
}
static bool retained(struct ln_n58_wal_evacuate *e){
    uint8_t sha[32];struct ln_n58_wal_publish *p=e->live;
    digest(p->snapshot,p->lease.snapshot_bytes,sha);if(!equal(sha,p->lease.snapshot_sha256,32))return false;
    digest(e->work->transaction.lease,4096,sha);if(!equal(sha,p->lease_sha256,32))return false;
    digest(e->work->transaction.head,4096,sha);return equal(sha,e->head_sha256,32);
}
static bool prepare_head(struct ln_n58_wal_evacuate *e){
    if(!retained(e))return fail(e,3);
    unsigned ce=e->live->policy.unit[e->live->lease.members[e->member]].ce;
    if(!ln_n58_wal_media_encode(LN_N58_WAL_MEDIA_HEAD,e->work->transaction.head,0,0,e->live->physical_bytes,
        e->base.wire[80+ce],e->work->transaction.encoded))return fail(e,4);
    digest(e->work->transaction.encoded,e->live->physical_bytes,e->encoded_sha256);
    e->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
}
bool ln_n58_wal_evacuate_begin(struct ln_n58_wal_evacuate *e,struct ln_n58_wal_publish *p,
    struct ln_n58_wal_evacuate_work *work){
    if(!span(e,sizeof(*e))||!span(p,sizeof(*p))||((uintptr_t)e&3u)||((uintptr_t)p&7u)||((uintptr_t)work&31u)||
       e->active||e->unsafe_latched||e->epoch>=p->epoch||!p->complete||p->active||p->error||p->unsafe_latched||
       p->mutation_started||p->baseline_merged||p->phase!=LN_N58_WAL_PUBLISH_DONE||p->verified_leases!=7u||
       p->writer->active||!p->writer->frozen||p->writer->unsafe_latched||p->writer->source->active||
       p->writer->source->unsafe_latched||p->writer->source->epoch!=p->epoch)return false;
    const struct ln_n58_wal_data *d=p->data;
    if(!d->complete||d->active||d->error||d->unsafe_latched||d->epoch!=p->epoch)return false;
    const void *in[]={p,p->work,p->writer,p->writer->source,p->snapshot,d,d->base,d->base->wire,d->base->policy,
        d->base->work,d->pins,d->init,d->overlay.wire,d->entry,d->work};
    const unsigned sizes[]={sizeof(*p),sizeof(*p->work),sizeof(*p->writer),sizeof(*p->writer->source),p->lease.snapshot_bytes,
        sizeof(*d),sizeof(*d->base),d->base->bytes,sizeof(*d->base->policy),sizeof(*d->base->work),sizeof(*d->pins),4096,
        d->overlay.bytes,d->slots*sizeof(*d->entry),sizeof(*d->work)};
    if(!separate(e,sizeof(*e),work,sizeof(*work)))return false;
    for(unsigned n=0;n<15;n++)if(!separate(e,sizeof(*e),in[n],sizes[n])||!separate(work,sizeof(*work),in[n],sizes[n]))return false;
    uint8_t sha[32];digest(p->snapshot,p->lease.snapshot_bytes,sha);if(!equal(sha,p->lease.snapshot_sha256,32))return false;
    *e=(struct ln_n58_wal_evacuate){.live=p,.work=work,.epoch=p->epoch};
    struct ln_n58_wal_mutate_work *w=&work->transaction;
    if(!ln_n58_wal_baseline_decode(&p->policy,d->init,d->pins,p->snapshot,p->lease.snapshot_bytes,&w->baseline,&e->base)||
       e->base.overlay.units!=d->overlay.units)return false;
    unsigned count=e->base.overlay.units,victim=count,target=count,best=128;
    uint32_t reserved[3];unsigned reserve;
    if(!ln_n58_wal_data_merge_reserves(d,reserved,&reserve))return false;
    for(unsigned u=0;u<count;u++){
        struct ln_n58_wal_data_unit expected;
        if(!ln_n58_wal_data_allocator_unit(d,u,&expected)||!ln_n58_wal_state_unit(&e->base.overlay,u,w->units+u)||
           !equal(&expected,w->units+u,24))return false;
        unsigned append=d->physical_high_water[u];if(append<w->units[u].append)append=w->units[u].append;
        if(append>128u)return false;
        w->units[u].append=(uint8_t)append;if(append)w->units[u].phase=LN_N58_WAL_DATA_ACTIVE;
        if(d->unreadable[u>>5]&(1u<<(u&31u)))continue;
        unsigned live=members(w->units+u);
        if(!append&&!live&&target==count&&!(reserved[u>>5]&(1u<<(u&31u))))target=u;
        if(append==128u&&live&&live<best){victim=u;best=live;}
    }
    if(victim==count||target==count||victim==target)return false;
    e->victim=victim;e->target=target;e->pages=best;
    for(unsigned n=0;n<16;n++){w->units[victim].committed[n]=0;w->units[target].committed[n]=0;}
    w->units[target].phase=LN_N58_WAL_DATA_ACTIVE;w->units[target].append=(uint8_t)best;
    for(unsigned n=0;n<best;n++)w->units[target].committed[n>>3]|=(uint8_t)(1u<<(n&7u));
    struct ln_n58_wal_state state={.sequence=e->base.overlay.sequence,.units=count,.unit=w->units};
    for(unsigned n=0;n<32;n++)state.baseline_sha256[n]=e->base.mapping_sha256[n];
    unsigned bytes=ln_n58_wal_state_bytes(count);
    if(!ln_n58_wal_state_encode(&p->policy,d->pins,e->base.sequence,&state,w->body,bytes)||
       !ln_n58_wal_lease_encode(&p->policy,&p->lease,w->lease))return false;
    digest(w->lease,4096,sha);if(!equal(sha,p->lease_sha256,32))return false;
    struct ln_n58_wal_head head={.generation=1,.body_bytes=bytes};
    for(unsigned n=0;n<32;n++)head.parent_sha256[n]=p->lease.snapshot_sha256[n];
    if(!ln_n58_wal_head_encode(&p->policy,w->lease,&head,w->body,w->head))return false;
    digest(w->head,4096,e->head_sha256);e->phase=SOURCE;e->active=true;
    p->mutation_started=true;p->writer->active=true;p->writer->source->active=true;return true;
}
bool ln_n58_wal_evacuate_step(struct ln_n58_wal_evacuate *e,uint32_t epoch){
    if(!span(e,sizeof(*e))||((uintptr_t)e&3u)||!e->active||e->epoch!=epoch)return false;
    if(!current(e))return fail(e,1);
    struct ln_n58_wal_publish *p=e->live;struct ln_n58_wal_writer *io=p->writer;
    struct ln_n58_wal_mutate_work *w=&e->work->transaction;
    const struct ln_n58_wal_data *d=p->data;
    if(e->phase==SOURCE){
        if(!retained(e)||e->copied>=e->pages)return fail(e,3);
        while(e->source_page<128u&&!(d->unit[e->victim].committed[e->source_page>>3]&(1u<<(e->source_page&7u))))e->source_page++;
        if(e->source_page>=128u)return fail(e,4);
        const struct ln_n58_wal_data_unit *u=d->unit+e->victim;
        if(!observed(e,io->source->read(io->source->context,u->ce,(uint32_t)u->block*128u+e->source_page,w->readback,p->physical_bytes)))return false;
        int bits=ln_n58_media_page_decode(w->readback,p->physical_bytes,e->base.wire[80+u->ce],true,e->work->data);
        if(bits<0)return fail(e,5);
        e->corrected_bits+=(unsigned)bits;
        const struct ln_n58_wal_data_entry *entry=d->entry+e->victim*128u+e->source_page;
        if(ln_read_le32(w->readback)!=entry->lpn||ln_read_le32(w->readback+4)!=entry->sequence||
           w->readback[8]!=255u||w->readback[9]!=LN_N58_WAL_DATA_TYPE)return fail(e,5);
        unsigned ce=w->units[e->target].ce;
        if(!ln_n58_wal_media_encode(LN_N58_WAL_MEDIA_DATA,e->work->data,entry->lpn,entry->sequence,p->physical_bytes,
            e->base.wire[80+ce],w->encoded))return fail(e,4);
        digest(w->encoded,p->physical_bytes,e->encoded_sha256);e->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
    }
    if(e->phase==LN_N58_WAL_PUBLISH_BASE_IDLE||e->phase==LN_N58_WAL_PUBLISH_FINAL_IDLE){
        if(!observed(e,io->idle(io->source->context)))return false;
        if(!retained(e))return fail(e,3);
        if(e->phase==LN_N58_WAL_PUBLISH_BASE_IDLE){if(e->copied!=e->pages)return fail(e,4);e->head_phase=true;e->member=0;return prepare_head(e);}
        if(e->verified!=7u)return fail(e,4);
        e->active=false;e->complete=true;e->phase=LN_N58_WAL_PUBLISH_DONE;io->active=false;io->source->active=false;return true;
    }
    unsigned ce;uint32_t row;
    if(e->head_phase){
        if(e->member>=3u)return fail(e,4);
        const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[e->member];ce=u->ce;row=(uint32_t)u->block*128u+p->parts+1u;
    }else{ce=w->units[e->target].ce;row=(uint32_t)w->units[e->target].block*128u+e->copied;}
    if(e->phase==LN_N58_WAL_PUBLISH_EMPTY){
        if(!observed(e,io->source->read(io->source->context,ce,row,w->readback,p->physical_bytes)))return false;
        for(unsigned n=0;n<p->physical_bytes;n++)if(w->readback[n]!=255u)return fail(e,5);
        e->phase=LN_N58_WAL_PUBLISH_PROGRAM;return true;
    }
    if(e->phase==LN_N58_WAL_PUBLISH_PROGRAM){
        uint8_t sha[32];digest(w->encoded,p->physical_bytes,sha);
        if(!retained(e)||!equal(sha,e->encoded_sha256,32))return fail(e,3);
        if(!observed(e,io->program(io->source->context,ce,row,w->encoded,p->physical_bytes)))return false;
        e->phase=LN_N58_WAL_PUBLISH_VERIFY;return true;
    }
    if(e->phase==LN_N58_WAL_PUBLISH_VERIFY){
        if(!observed(e,io->source->read(io->source->context,ce,row,w->readback,p->physical_bytes)))return false;
        uint8_t sha[32];digest(w->readback,p->physical_bytes,sha);if(!equal(sha,e->encoded_sha256,32))return fail(e,5);
        if(!e->head_phase){e->copied++;e->source_page++;e->phase=e->copied==e->pages?LN_N58_WAL_PUBLISH_BASE_IDLE:SOURCE;return true;}
        e->verified|=1u<<e->member;e->member++;
        if(e->member==3u){e->phase=LN_N58_WAL_PUBLISH_FINAL_IDLE;return true;}
        return prepare_head(e);
    }
    return fail(e,4);
}
