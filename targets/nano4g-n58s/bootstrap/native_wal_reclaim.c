#include "native_wal_reclaim.h"
#include "native_wal_media.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include "native_wal_verify.h"
#ifdef LN_N58_OS_PUBLICATION_SOURCE
/* Only the physical backend, after two complete raw FF reads of every row,
 * may satisfy the pending erase. Generic callbacks keep the explicit FF pass. */
struct erase_readback { unsigned ce,block,bytes;bool verified; };
static struct erase_readback *pending_erase;
void ln_n58_wal_observe_erased_block(unsigned ce,unsigned block,unsigned bytes){
    struct erase_readback *e=pending_erase;
    if(e&&e->ce==ce&&e->block==block&&e->bytes==bytes)e->verified=true;
}
#endif
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool fail(struct ln_n58_wal_reclaim *r,unsigned error){
    r->error=error;r->active=r->complete=false;r->phase=LN_N58_WAL_RECLAIM_FAILED;
    r->live->writer->active=false;r->live->writer->source->active=false;return false;
}
static bool current(struct ln_n58_wal_reclaim *r){
    struct ln_n58_wal_publish *p=r->live;struct ln_n58_wal_writer *w=p->writer;
    if(p->complete&&!p->active&&!p->unsafe_latched&&(r->data_mode?p->data_reclamation_started:p->reclamation_started)&&w->active&&w->frozen&&
       !w->unsafe_latched&&w->source->epoch==r->epoch&&w->source->active&&!w->source->unsafe_latched)return true;
    r->unsafe_latched=w->unsafe_latched=w->source->unsafe_latched=true;return false;
}
static bool observed(struct ln_n58_wal_reclaim *r,enum ln_n58_recovery_read_result status){
    if(!current(r))return fail(r,1);
    if(status==LN_N58_RECOVERY_READ_IDLE)return true;
    if(status!=LN_N58_RECOVERY_READ_FAILED){
        r->unsafe_latched=r->live->writer->unsafe_latched=r->live->writer->source->unsafe_latched=true;return fail(r,1);
    }
    return fail(r,2);
}
static bool retained_lease(struct ln_n58_wal_reclaim *r){
    struct ln_n58_wal_publish *p=r->live;
    /* Keep the cached expected frame immutable. This destination is replaced
     * by the independent physical read only after all CPU checks succeed. */
    if(!ln_n58_wal_lease_encode(&p->policy,&p->lease,r->work->readback))return false;
    return ln_n58_wal_matches(r->work->readback,4096,p->lease_sha256);
}
static bool retained(struct ln_n58_wal_reclaim *r){
    struct ln_n58_wal_publish *p=r->live;
    if(!ln_n58_wal_matches(p->snapshot,p->lease.snapshot_bytes,p->lease.snapshot_sha256))return false;
    return retained_lease(r);
}
static bool prefix_lease_current(struct ln_n58_wal_reclaim *r){
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    /* The publisher bound the exact policy and lease to their canonical wire
     * digest before programming. BASE samples only need that binding. */
    return ln_n58_wal_publish_lease_current(r->live);
#else
    return retained_lease(r);
#endif
}
static bool prefix_prepare(struct ln_n58_wal_reclaim *r){
    struct ln_n58_wal_publish *p=r->live;
    struct ln_n58_wal_reclaim_prefix *c=&r->prefix_cache;
    bool repeat=r->prefix_samples!=0,lease=r->index==p->parts;
    if(p->epoch!=r->epoch||!p->physical_bytes||p->physical_bytes>sizeof(r->work->encoded))return false;
    if(repeat){
        if(!c->valid||c->live!=p||c->source!=p->writer->source||c->work!=r->work||
           c->snapshot!=p->snapshot||c->epoch!=r->epoch||c->member!=r->member||c->index!=r->index||
           c->physical_bytes!=p->physical_bytes||c->snapshot_bytes!=p->lease.snapshot_bytes||
           !equal(c->lease_sha256,p->lease_sha256,32))return false;
        if(!ln_n58_wal_matches(r->work->frame,4096,c->frame_sha256))return false;
        if(!ln_n58_wal_matches(r->work->encoded,p->physical_bytes,c->encoded_sha256))return false;
    }else if(c->valid)return false;
    /* Every LEASE-prefix sample keeps the complete snapshot check. Other
     * samples retain canonical lease identity; the frozen source gets its
     * full check again after idle, before each erase and at completion. */
    if(lease?!retained(r):!prefix_lease_current(r))return false;
    const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[r->member];
    if(u->ce>=4u)return false;
    uint32_t row=(uint32_t)u->block*128u+r->index;
    unsigned parity=p->data->base->wire[80+u->ce];
    if(repeat)return c->ce==u->ce&&c->row==row&&c->parity==parity;
    if(lease){for(unsigned n=0;n<4096u;n++)r->work->frame[n]=r->work->readback[n];}
    else if(!ln_n58_wal_snapshot_encode_digest(&p->policy,p->snapshot,p->lease.snapshot_bytes,
        r->index,p->lease.snapshot_sha256,r->work->frame))return false;
    if(!ln_n58_wal_media_encode(lease?LN_N58_WAL_MEDIA_LEASE:LN_N58_WAL_MEDIA_SNAPSHOT,
        r->work->frame,0,0,p->physical_bytes,parity,r->work->encoded))return false;
    *c=(struct ln_n58_wal_reclaim_prefix){.live=p,.source=p->writer->source,.work=r->work,.snapshot=p->snapshot,
        .epoch=r->epoch,.member=r->member,.index=r->index,.ce=u->ce,.row=row,
        .physical_bytes=p->physical_bytes,.snapshot_bytes=p->lease.snapshot_bytes,.parity=parity,.valid=true};
    for(unsigned n=0;n<32u;n++)c->lease_sha256[n]=p->lease_sha256[n];
    ln_n58_wal_seal(r->work->frame,4096,c->frame_sha256);ln_n58_wal_seal(r->work->encoded,p->physical_bytes,c->encoded_sha256);
    return true;
}
static void next_victim(struct ln_n58_wal_reclaim *r){
    while(r->victim<r->units&&!(r->victims[r->victim>>5]&(1u<<(r->victim&31u))))r->victim++;
    r->page=0;r->phase=r->victim==r->units?LN_N58_WAL_RECLAIM_FINAL_IDLE:LN_N58_WAL_RECLAIM_ERASE;
}
static bool begin(struct ln_n58_wal_reclaim *r,struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_scan *s,struct ln_n58_wal_reclaim_work *work,bool data_mode){
    if(!span(r,sizeof(*r))||!span(p,sizeof(*p))||(!data_mode&&!span(s,sizeof(*s)))||((uintptr_t)r&3u)||
       ((uintptr_t)p&7u)||(!data_mode&&((uintptr_t)s&7u))||((uintptr_t)work&31u)||r->active||r->unsafe_latched||
       !p->complete||p->active||p->error||p->unsafe_latched||p->baseline_merged||(data_mode?p->data_reclamation_started:p->reclamation_started)||p->mutation_started||p->verified_leases!=7u||
       p->phase!=LN_N58_WAL_PUBLISH_DONE||!p->writer->erase||p->writer->active||p->writer->unsafe_latched||
       !p->writer->frozen||p->writer->source->active||p->writer->source->unsafe_latched||
       p->writer->source->epoch!=p->epoch||r->epoch>=p->epoch||
       (!data_mode&&(s->epoch!=p->epoch||!equal(&s->policy,&p->policy,sizeof(s->policy)))))return false;
    const struct ln_n58_wal_data *d=p->data;
    if(!d->complete||d->active||d->error||d->unsafe_latched||d->epoch!=p->epoch)return false;
    const void *in[]={p,p->work,p->writer,p->writer->source,p->snapshot,data_mode?(const void*)d:(const void*)s,d,d->base,d->base->wire,d->base->work,
        d->base->policy,d->pins,d->init,d->overlay.wire,d->entry,d->work};
    const unsigned sizes[]={sizeof(*p),sizeof(*p->work),sizeof(*p->writer),sizeof(*p->writer->source),p->lease.snapshot_bytes,
        data_mode?sizeof(*d):sizeof(*s),sizeof(*d),sizeof(*d->base),d->base->bytes,sizeof(*d->base->work),sizeof(*d->base->policy),sizeof(*d->pins),4096,
        d->overlay.bytes,d->slots*sizeof(*d->entry),sizeof(*d->work)};
    if(!separate(r,sizeof(*r),work,sizeof(*work)))return false;
    for(unsigned n=0;n<16;n++)if(!separate(r,sizeof(*r),in[n],sizes[n])||!separate(work,sizeof(*work),in[n],sizes[n]))return false;
    if(!data_mode){uint64_t number;if(!ln_n58_wal_scan_next_lease(s,s->epoch,&number)||number!=p->lease.number)return false;}
    struct ln_n58_wal_reclaim next={.live=p,.work=work,.epoch=p->epoch,.phase=LN_N58_WAL_RECLAIM_PREFIX,
        .units=data_mode?d->overlay.units:p->policy.units,.active=true,.data_mode=data_mode};
    if(!next.units||next.units>80u)return false;
    for(unsigned unit=0;unit<next.units;unit++){
        if(data_mode){
            struct ln_n58_wal_data_unit u;
            if(!ln_n58_wal_data_allocator_unit(d,unit,&u))return false;
            next.tuple[unit]=(struct ln_n58_wal_unit){.block=u.block,.ce=u.ce};
            bool empty=true;for(unsigned j=0;j<16;j++)if(u.committed[j])empty=false;
            if(!empty||!d->physical_high_water[unit]||(d->unreadable[unit>>5]&(1u<<(unit&31u))))continue;
            if(ln_n58_recovery_pins_protected(d->pins,u.ce,(uint32_t)u.block*128u))return false;
            next.victims[unit>>5]|=1u<<(unit&31u);continue;
        }
        bool active=false;for(unsigned m=0;m<3;m++)if(p->lease.members[m]==unit)active=true;
        const struct ln_n58_wal_unit *u=p->policy.unit+unit;
        next.tuple[unit].block=u->block;next.tuple[unit].ce=u->ce;next.tuple[unit].reserved=0;
        if(active||!s->high_water[unit]||(s->unreadable[unit>>5]&(1u<<(unit&31u)))||
           (p->lease.retired[unit>>3]&(1u<<(unit&7u))))continue;
        if(ln_n58_recovery_pins_protected(d->pins,u->ce,(uint32_t)u->block*128u))return false;
        next.victims[unit>>5]|=1u<<(unit&31u);
    }
    *r=next;
    if(!retained(r)){r->active=false;r->error=3;r->phase=LN_N58_WAL_RECLAIM_FAILED;return false;}
    if(data_mode)p->data_reclamation_started=true;else p->reclamation_started=true;
    p->writer->active=true;p->writer->source->active=true;return true;
}
bool ln_n58_wal_reclaim_begin(struct ln_n58_wal_reclaim *r,struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_scan *s,struct ln_n58_wal_reclaim_work *work){return begin(r,p,s,work,false);}
bool ln_n58_wal_reclaim_data_begin(struct ln_n58_wal_reclaim *r,struct ln_n58_wal_publish *p,
    struct ln_n58_wal_reclaim_work *work){return begin(r,p,0,work,true);}
#ifdef LN_N58_OS_PUBLICATION_SOURCE
bool ln_n58_wal_reclaim_group_data_begin(struct ln_n58_wal_reclaim *r,struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_reclaim *m,struct ln_n58_wal_reclaim_work *work){
    if(!span(m,sizeof(*m))||!separate(m,sizeof(*m),r,sizeof(*r))||
       !separate(m,sizeof(*m),work,sizeof(*work))||!p||!p->adopted_merge||
       m->live!=p||m->epoch!=p->epoch||m->work!=work||!m->complete||m->active||m->paused||
       m->error||m->unsafe_latched||m->data_mode||m->phase!=LN_N58_WAL_RECLAIM_DONE||
       m->victim!=m->units||m->units!=p->policy.units||m->verified!=m->erased||
       m->member!=3u||m->index||p->head_owner||p->pending_head||p->head_failed||p->head_generation||
       !p->reclamation_started||!ln_n58_wal_publish_lease_current(p)||
       !m->units||m->units>80u||!equal(m->tuple,p->policy.unit,m->units*sizeof(m->tuple[0])))return false;
    /* The exclusive group owner enters directly after the metadata final idle.
     * Its fresh double-read covered every current BASE/LEASE. The only erases
     * since those reads were older metadata units, outside all three replicas. */
    const struct ln_n58_wal_reclaim_prefix *c=&m->prefix_cache;
    bool pristine=!m->first_mismatch_valid&&!p->reclaim_corrected_members&&!c->valid&&
        c->live==p&&c->source==p->writer->source&&c->work==work&&c->snapshot==p->snapshot&&
        c->epoch==p->epoch&&c->member==2u&&c->index==p->parts&&equal(c->lease_sha256,p->lease_sha256,32);
    for(unsigned j=0;j<3u;j++){
        unsigned unit=p->lease.members[j];
        if(unit>=m->units||unit>=80u||p->verified_base[j]!=p->parts||
           (m->victims[unit/32u]&(1u<<(unit%32u))))return false;
    }
    if(!begin(r,p,0,work,true))return false;
    if(pristine){r->member=3u;r->phase=LN_N58_WAL_RECLAIM_BARRIER;}
    return true;
}
#endif
bool ln_n58_wal_reclaim_step(struct ln_n58_wal_reclaim *r,uint32_t epoch){
    if(!span(r,sizeof(*r))||((uintptr_t)r&3u)||!r->active||r->paused||r->epoch!=epoch)return false;
    if(!current(r))return fail(r,1);
    struct ln_n58_wal_publish *p=r->live;struct ln_n58_wal_writer *io=p->writer;
    if(r->phase==LN_N58_WAL_RECLAIM_PREFIX){
        unsigned corrected_members=p->reclaim_corrected_members;
        if(r->member>=3u||r->index>p->parts||
           (corrected_members&~7u)||(corrected_members&&(corrected_members&(corrected_members-1u))))return fail(r,3);
        bool lease=r->index==p->parts;
        if(!prefix_prepare(r))return fail(r,3);
        const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[r->member];
        if(!observed(r,io->source->read(io->source->context,u->ce,(uint32_t)u->block*128u+r->index,r->work->readback,p->physical_bytes)))return false;
        r->prefix_samples++;
        if(!equal(r->work->readback,r->work->encoded,p->physical_bytes)){
            if(!r->first_mismatch_valid){
                r->first_ce=u->ce;r->first_row=(uint32_t)u->block*128u+r->index;
                r->first_member=r->member;r->first_index=r->index;r->first_bytes=p->physical_bytes;
                r->first_difference=p->physical_bytes;
                for(unsigned n=0;n<4352u;n++){
                    r->work->first_expected[n]=n<p->physical_bytes?r->work->encoded[n]:255u;
                    r->work->first_actual[n]=n<p->physical_bytes?r->work->readback[n]:255u;
                    if(n<p->physical_bytes&&r->first_difference==p->physical_bytes&&
                       r->work->encoded[n]!=r->work->readback[n])r->first_difference=n;
                }
                r->first_mismatch_valid=true;
            }
            bool corrected_match=false;
            /* A late ordinary correctable BASE read must not permanently retire
             * a domain or strand an otherwise recoverable lease. The new-copy
             * program barrier is already complete and is never relaxed here.
             * Preserve first_actual/readback before this mutating decode. */
            if(!lease&&(!corrected_members||corrected_members==(1u<<r->member))){
                for(unsigned n=0;n<p->physical_bytes;n++)r->work->corrected[n]=r->work->readback[n];
                unsigned bits=0;
                enum ln_n58_wal_media_kind kind=ln_n58_wal_media_decode(r->work->corrected,
                    p->physical_bytes,p->data->base->wire[80+u->ce],r->work->decoded,&bits);
                corrected_match=kind==LN_N58_WAL_MEDIA_SNAPSHOT&&bits&&bits<=2u&&
                    equal(r->work->decoded,r->work->frame,4096)&&
                    equal(r->work->corrected,r->work->encoded,p->physical_bytes);
                if(corrected_match){
                    p->reclaim_corrected_members|=1u<<r->member;
                    r->prefix_corrected_samples++;r->prefix_corrected_bits+=bits;
                }
            }
            if(!corrected_match){
                r->prefix_matches=0;
                if(++r->prefix_mismatches>1u||r->prefix_samples>=4u)return fail(r,4);
                return true;
            }
        }
        if(++r->prefix_matches<2u){if(r->prefix_samples>=4u)return fail(r,4);return true;}
        r->prefix_samples=r->prefix_matches=r->prefix_mismatches=0;
        r->prefix_cache.valid=false;
        r->index++;if(r->index==p->parts+1u){r->index=0;r->member++;}
        if(r->member==3u)r->phase=LN_N58_WAL_RECLAIM_BARRIER;
        return true;
    }
    if(r->phase==LN_N58_WAL_RECLAIM_BARRIER||r->phase==LN_N58_WAL_RECLAIM_FINAL_IDLE){
        if(!observed(r,io->idle(io->source->context)))return false;
        if(!retained(r))return fail(r,3);
        if(r->phase==LN_N58_WAL_RECLAIM_BARRIER){next_victim(r);return true;}
        if(r->verified!=r->erased)return fail(r,3);
        r->active=false;r->complete=true;r->phase=LN_N58_WAL_RECLAIM_DONE;io->active=false;io->source->active=false;return true;
    }
    if(r->victim>=r->units||!(r->victims[r->victim>>5]&(1u<<(r->victim&31u))))return fail(r,3);
    const struct ln_n58_wal_unit *u=r->tuple+r->victim;
    if(r->phase==LN_N58_WAL_RECLAIM_ERASE){
        if(!retained(r))return fail(r,3);
#ifdef LN_N58_OS_PUBLICATION_SOURCE
        if(pending_erase)return fail(r,3);
        struct erase_readback e={.ce=u->ce,.block=u->block,.bytes=p->physical_bytes};
        pending_erase=&e;
#endif
        enum ln_n58_recovery_read_result status=io->erase(io->source->context,u->ce,u->block);
#ifdef LN_N58_OS_PUBLICATION_SOURCE
        pending_erase=0;
#endif
        if(!observed(r,status))return false;
#ifdef LN_N58_OS_PUBLICATION_SOURCE
        if(e.verified){r->erased++;r->verified++;r->victim++;next_victim(r);return true;}
#endif
        r->erased++;r->phase=LN_N58_WAL_RECLAIM_FF;r->page=0;return true;
    }
    if(r->phase==LN_N58_WAL_RECLAIM_FF){
        if(r->page>=128u)return fail(r,3);
        if(!observed(r,io->source->read(io->source->context,u->ce,(uint32_t)u->block*128u+r->page,r->work->readback,p->physical_bytes)))return false;
        if(!ln_n58_wal_media_erased(r->work->readback,p->physical_bytes))return fail(r,4);
        r->page++;if(r->page==128u){r->verified++;r->victim++;next_victim(r);}return true;
    }
    return fail(r,3);
}
bool ln_n58_wal_reclaim_pause(struct ln_n58_wal_reclaim *r){
    if(!r||!r->active||r->paused||r->data_mode||r->error||r->unsafe_latched||
       !current(r)||r->live->pending_head||r->live->head_failed)return false;
    r->live->writer->active=false;r->live->writer->source->active=false;r->paused=true;
    return true;
}
bool ln_n58_wal_reclaim_background_step(struct ln_n58_wal_reclaim *r){
    if(!r||!r->active||!r->paused||r->data_mode||r->error||r->unsafe_latched)return false;
    struct ln_n58_wal_publish *p=r->live;struct ln_n58_wal_writer *w=p->writer;
    if(!p->complete||p->active||p->error||p->unsafe_latched||p->epoch!=r->epoch||
       p->head_failed||p->pending_head||w->active||!w->frozen||w->unsafe_latched||
       w->consumed_epoch!=r->epoch||w->source->epoch!=r->epoch||w->source->active||w->source->unsafe_latched)return false;
    r->paused=false;w->active=w->source->active=true;
    if(!ln_n58_wal_reclaim_step(r,r->epoch))return false;
    return r->complete||ln_n58_wal_reclaim_pause(r);
}
bool ln_n58_wal_reclaim_abandon(struct ln_n58_wal_reclaim *r){
    if(!r||!r->paused||!r->active||r->data_mode||r->error||r->unsafe_latched||
       r->live->pending_head||r->live->writer->active||r->live->writer->source->active)return false;
    r->active=r->paused=false;r->phase=LN_N58_WAL_RECLAIM_FAILED;
    return true;
}

unsigned ln_n58_wal_reclaim_write_budget(const struct ln_n58_wal_reclaim *r){
    if(!r||!r->live||r->data_mode||r->live->parts>64u||!r->live->parts||r->units>80u)return 0;
    unsigned victims=0;for(unsigned n=0;n<r->units;n++)if(r->victims[n>>5]&(1u<<(n&31u)))victims++;
    unsigned slots=127u-r->live->parts;
    unsigned operations=3u*(r->live->parts+1u)*4u+victims*129u+2u;
    return (operations+slots-1u)/slots;
}
