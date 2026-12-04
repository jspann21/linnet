#include "native_wal_mutate.h"
#include "native_wal_media.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include "native_wal_verify.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
#ifdef LN_N58_OS_MUTATION_GRANT
static bool grant_current(const struct ln_n58_wal_mutate *);
static bool frame_binding(const struct ln_n58_wal_mutate *,uint8_t *);
static bool refuse_grant(struct ln_n58_wal_mutate *m){
    /* A damaged retained pointer cannot select the owner to release. The IO
     * caller fences the failed operation; keep all borrowed buffers held. */
    m->active=m->complete=false;m->unsafe_latched=true;m->error=3;
    m->phase=LN_N58_WAL_PUBLISH_FAILED;return false;
}
#endif
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
#ifdef LN_N58_OS_MUTATION_GRANT
#include "storage_timing.h"
struct ln_n58_storage_time ln_n58_nand_program_time,ln_n58_witness_compare_time,ln_n58_witness_save_time;
enum ln_n58_read_role ln_n58_current_read_role;
struct ln_n58_storage_time ln_n58_read_by_role[3];
#include "native_wal_digest_match.h"
/* Valid only on the synchronous program call stack. The enclosing WAL has
 * already observed the target blank and must independently read it back
 * before publishing any HEAD. Other physical writers have no such caller. */
struct wal_data_readbacks {unsigned ce;uint32_t row;const uint8_t *frame;unsigned bytes;};
static const struct wal_data_readbacks *programming_data;
bool ln_n58_wal_has_data_readbacks(unsigned ce,uint32_t row,const uint8_t *frame,unsigned bytes){
    const struct wal_data_readbacks *p=programming_data;
    return p&&p->ce==ce&&p->row==row&&p->frame==frame&&p->bytes==bytes;
}
#else
static bool matches_digest(const void *p,unsigned n,const uint8_t expected[32]){
    uint8_t sha[32];digest(p,n,sha);return equal(sha,expected,32);
}
#endif
static bool fail(struct ln_n58_wal_mutate *m,unsigned error){
    m->live->head_failed=true;
    m->active=m->complete=false;m->error=error;m->phase=LN_N58_WAL_PUBLISH_FAILED;
    m->live->writer->active=false;m->live->writer->source->active=false;return false;
}
static bool source_current(struct ln_n58_wal_mutate *m){
    struct ln_n58_wal_writer *w=m->live->writer;
    if(w->source->epoch==m->epoch&&w->source->active&&!w->source->unsafe_latched&&w->active&&w->frozen&&!w->unsafe_latched&&
       m->live->complete&&m->live->mutation_started&&!m->live->active&&!m->live->unsafe_latched&&
       m->live->pending_head==m&&!m->live->head_failed)return true;
    m->unsafe_latched=w->unsafe_latched=w->source->unsafe_latched=true;return false;
}
static bool observed(struct ln_n58_wal_mutate *m,enum ln_n58_recovery_read_result result){
#ifdef LN_N58_OS_MUTATION_GRANT
    if(!grant_current(m))return refuse_grant(m);
    if(m->phase==LN_N58_WAL_PUBLISH_EMPTY||m->phase==LN_N58_WAL_PUBLISH_PROGRAM||m->phase==LN_N58_WAL_PUBLISH_VERIFY){
        if(!frame_binding(m,0))return fail(m,3);
    }
#endif
    if(!source_current(m))return fail(m,1);
    if(result==LN_N58_RECOVERY_READ_IDLE)return true;
    if(result!=LN_N58_RECOVERY_READ_FAILED){
        m->unsafe_latched=m->live->writer->unsafe_latched=m->live->writer->source->unsafe_latched=true;return fail(m,1);
    }
    return fail(m,2);
}
static void plan_digest(const struct ln_n58_wal_mutate *m,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,(const uint8_t *)&m->pages,sizeof(m->pages));
    ln_sha256_update(&h,(const uint8_t *)m->plan,sizeof(m->plan));ln_sha256_finish(&h,out);
}
#ifdef LN_N58_OS_MUTATION_GRANT
static bool capture_grant(struct ln_n58_wal_mutate *m){
    struct ln_n58_wal_mutate_grant *g=&m->grant;
    const struct ln_n58_wal_publish *p=m->live;
    *g=(struct ln_n58_wal_mutate_grant){.self=m,.previous=m->previous,.live=p,.work=m->work,.data=p->data,
        .writer=p->writer,.pins=p->data->pins,.payload=m->payload,.snapshot=p->snapshot,.io=*p->writer,
        .source=*p->writer->source,.lease=p->lease,.epoch=m->epoch,.generation=m->generation,.pages=m->pages,
        .physical_bytes=p->physical_bytes,.parts=p->parts};
    __builtin_memcpy(g->plan,m->plan,sizeof(g->plan));
    for(unsigned n=0;n<m->pages;n++){
        const struct ln_n58_wal_data_unit *u=m->work->units+m->plan[n].unit;
        g->data_target[n]=(struct ln_n58_wal_mutate_target){.row=(uint32_t)u->block*128u+m->plan[n].page,
            .ce=u->ce,.parity=p->snapshot[80u+u->ce]};
        if(m->pages==1u)__builtin_memcpy(g->payload_page_sha256[n],m->payload_sha256,32);
        else ln_n58_wal_seal(m->payload+n*4096u,4096,g->payload_page_sha256[n]);
    }
    /* This RAM-only commitment binds the ordered vector of fresh page hashes.
     * Rechecking each page against the sealed grant at both publication
     * boundaries proves the same byte sequence without hashing it again. */
    if(m->pages>1u)
        digest((const uint8_t *)g->payload_page_sha256,m->pages*32u,m->payload_sha256);
    for(unsigned n=0;n<3;n++){
        const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[n];
        g->head_target[n]=(struct ln_n58_wal_mutate_target){.row=(uint32_t)u->block*128u+p->parts+m->generation,
            .ce=u->ce,.parity=p->snapshot[80u+u->ce]};
    }
    for(unsigned n=0;n<32;n++){
        g->plan_sha256[n]=m->plan_sha256[n];g->head_sha256[n]=m->head_sha256[n];g->payload_sha256[n]=m->payload_sha256[n];
        g->previous_sha256[n]=m->previous_sha256[n];g->lease_sha256[n]=p->lease_sha256[n];
    }
    ln_n58_wal_seal(&p->policy,sizeof(p->policy),g->policy_sha256);
    digest((const uint8_t *)&m->base,sizeof(m->base),g->baseline_view_sha256);
    if(m->previous){
        /* predecessor_baseline checked these exact bytes before copying them.
         * Check the copy against that same digest before granting it. */
        if(!matches_digest(&m->work->baseline,sizeof(m->work->baseline),m->previous->grant.baseline_work_sha256)||
           !matches_digest(p->data->pins,sizeof(*p->data->pins),m->previous->grant.pins_sha256))return false;
        __builtin_memcpy(g->baseline_work_sha256,m->previous->grant.baseline_work_sha256,32);
    }else ln_n58_wal_seal(&m->work->baseline,sizeof(m->work->baseline),g->baseline_work_sha256);
    if(m->previous)__builtin_memcpy(g->pins_sha256,m->previous->grant.pins_sha256,32);
    else ln_n58_wal_seal(p->data->pins,sizeof(*p->data->pins),g->pins_sha256);
    ln_n58_wal_seal(g,sizeof(*g),m->grant_sha256);return true;
}
static bool grant_current(const struct ln_n58_wal_mutate *m){
    const struct ln_n58_wal_mutate_grant *g=&m->grant;
    if(!matches_digest(g,sizeof(*g),m->grant_sha256)||g->self!=m||m->live!=g->live||m->work!=g->work||m->payload!=g->payload||
       m->previous!=g->previous||m->epoch!=g->epoch||m->generation!=g->generation||m->pages!=g->pages||
       !m->pages||m->pages>LN_N58_WAL_RUN_PAGES||m->at>=m->pages||m->member>3u||!equal(m->plan_sha256,g->plan_sha256,32)||
       !equal(m->head_sha256,g->head_sha256,32)||!equal(m->payload_sha256,g->payload_sha256,32)||
       !equal(m->previous_sha256,g->previous_sha256,32))return false;
    if(!equal(m->plan,g->plan,sizeof(g->plan)))return false;
    const struct ln_n58_wal_mutate_plan *plan=m->plan+m->at;
    if(m->lpn!=plan->lpn||m->sequence!=plan->sequence||m->unit!=plan->unit||m->page!=plan->page||
       (m->head_phase&&m->at+1u!=m->pages))return false;
    const struct ln_n58_wal_data_unit *unit=m->work->units+plan->unit;
    if(unit->ce!=g->data_target[m->at].ce||
       (uint32_t)unit->block*128u+plan->page!=g->data_target[m->at].row)return false;
    const struct ln_n58_wal_publish *p=m->live;
    if(p->writer!=g->writer||p->data!=g->data||p->data->pins!=g->pins||p->data->epoch!=g->epoch||
       p->epoch!=g->epoch||p->snapshot!=g->snapshot||p->parts!=g->parts||p->physical_bytes!=g->physical_bytes||
       p->verified_leases!=7u||!equal(&p->lease,&g->lease,sizeof(g->lease))||!equal(p->lease_sha256,g->lease_sha256,32)||
       p->writer->source!=g->io.source||p->writer->program!=g->io.program||p->writer->idle!=g->io.idle||
       p->writer->erase!=g->io.erase||p->writer->consumed_epoch!=g->epoch||p->writer->source->read!=g->source.read||
       p->writer->source->context!=g->source.context||p->writer->source->epoch!=g->epoch)return false;
    return matches_digest(&p->policy,sizeof(p->policy),g->policy_sha256);
}
static const struct ln_n58_wal_mutate_target *target(const struct ln_n58_wal_mutate *m){
    return m->head_phase?(m->member<3u?m->grant.head_target+m->member:0):m->grant.data_target+m->at;
}
static bool frame_binding(const struct ln_n58_wal_mutate *m,uint8_t *seal){
    struct {uint8_t grant[32];uint32_t id;uint8_t encoded[32];} input;
    _Static_assert(sizeof(input)==68,"frame binding wire size");
    __builtin_memcpy(input.grant,m->grant_sha256,32);__builtin_memcpy(input.encoded,m->encoded_sha256,32);
    input.id=m->head_phase?LN_N58_WAL_RUN_PAGES+m->member:m->at;
    if(seal){ln_n58_wal_seal(&input,sizeof(input),seal);return true;}
    return matches_digest(&input,sizeof(input),m->frame_sha256);
}
static bool encode_granted(struct ln_n58_wal_mutate *m){
    const struct ln_n58_wal_mutate_target *t=target(m);
    const uint8_t *in=m->head_phase?m->work->head:m->payload+m->at*4096u;
    if(!t||!matches_digest(in,4096,m->head_phase?m->grant.head_sha256:m->grant.payload_page_sha256[m->at]))return fail(m,3);
    /* The HEAD wire image contains no physical row or bank number. A verified
     * replica with the same parity is already the exact input for the next
     * bank. Bind it to the next granted target only after checking every byte. */
    if(m->head_phase&&m->member&&m->verified==(1u<<m->member)-1u&&
       t->parity==m->grant.head_target[m->member-1u].parity){
        if(!ln_n58_wal_matches(m->work->encoded,m->grant.physical_bytes,m->encoded_sha256))return fail(m,3);
        frame_binding(m,m->frame_sha256);m->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
    }
    if(!ln_n58_wal_media_encode(m->head_phase?LN_N58_WAL_MEDIA_HEAD:LN_N58_WAL_MEDIA_DATA,in,
       m->head_phase?0:m->lpn,m->head_phase?0:m->sequence,m->grant.physical_bytes,t->parity,m->work->encoded))return fail(m,4);
    ln_n58_wal_seal(m->work->encoded,m->grant.physical_bytes,m->encoded_sha256);
    frame_binding(m,m->frame_sha256);m->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
}
static bool full_input_barrier(const struct ln_n58_wal_mutate *m){
    return m->phase==LN_N58_WAL_PUBLISH_DONE||
        (m->head_phase&&!m->member&&m->phase==LN_N58_WAL_PUBLISH_PROGRAM);
}
/* A later replica uses the exact HEAD already programmed and independently
 * read back at member zero. The receipt binds this transaction's original
 * payload, BASE, lease, HEAD, physical targets, source and epoch through its
 * grant. No live BASE byte is used to encode or place a replica. */
static void first_head_receipt(const struct ln_n58_wal_mutate *m,uint8_t stage,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,m->grant_sha256,32);
    ln_sha256_update(&h,&stage,1);ln_sha256_finish(&h,out);
}
static bool first_head_current(const struct ln_n58_wal_mutate *m){
    if(!m->head_phase)return m->verified==0u&&m->member==0u;
    if(m->member>3u||m->verified!=(1u<<m->member)-1u)return false;
    if(!m->member&&m->phase!=LN_N58_WAL_PUBLISH_VERIFY)return true;
    uint8_t expected[32];first_head_receipt(m,m->member?2u:1u,expected);
    return equal(expected,m->first_head_receipt,32);
}
#endif
static bool retained(struct ln_n58_wal_mutate *m){
    if(!m->pages||m->pages>LN_N58_WAL_RUN_PAGES||m->at>=m->pages)return false;
#ifndef LN_N58_OS_MUTATION_GRANT
    uint8_t plan_sha[32];
    plan_digest(m,plan_sha);if(!equal(plan_sha,m->plan_sha256,32))return false;
#endif
    const struct ln_n58_wal_mutate_plan *at=m->plan+m->at;
    if(m->lpn!=at->lpn||m->sequence!=at->sequence||m->unit!=at->unit||m->page!=at->page||
       (m->head_phase&&m->at+1u!=m->pages))return false;
    if(m->live->head_failed||m->live->pending_head!=m||m->live->head_owner!=m->previous||
       m->live->head_generation+1u!=m->generation||
       (m->previous&&!equal(m->live->head_sha256,m->previous_sha256,32)))return false;
#ifdef LN_N58_OS_MUTATION_GRANT
    /* While staging DATA, only granted source bytes, coding parameters and
     * rows are consumed. An unrelated BASE drift can leave this transaction's
     * private orphan DATA rows. The first HEAD rechecks the full
     * BASE and payload. Further replicas use its sealed, verified bytes.
     * View adoption repeats the full check before an ACK. */
    if(full_input_barrier(m)){
        for(unsigned page=0;page<m->pages;page++)
            if(!matches_digest(m->payload+page*4096u,4096u,m->grant.payload_page_sha256[page]))return false;
        if(!matches_digest(m->live->snapshot,m->live->lease.snapshot_bytes,m->live->lease.snapshot_sha256))return false;
    }else{
        if(!matches_digest(m->payload+m->at*4096u,4096,m->grant.payload_page_sha256[m->at]))return false;
    }
#else
    if(!matches_digest(m->payload,m->pages*4096u,m->payload_sha256)||
       !matches_digest(m->live->snapshot,m->live->lease.snapshot_bytes,m->live->lease.snapshot_sha256))return false;
#endif
    return matches_digest(m->work->head,4096,m->head_sha256)&&
        matches_digest(m->work->lease,4096,m->live->lease_sha256);
}
static bool prepare_head(struct ln_n58_wal_mutate *m){
#ifdef LN_N58_OS_MUTATION_GRANT
    return encode_granted(m);
#else
    /* Caller checked retained() in this same step, without an intervening
     * callback. Preserve that check at each call site rather than repeat it. */
    unsigned ce=m->live->policy.unit[m->live->lease.members[m->member]].ce;
    if(!ln_n58_wal_media_encode(LN_N58_WAL_MEDIA_HEAD,m->work->head,0,0,m->live->physical_bytes,
        m->base.wire[80+ce],m->work->encoded))return fail(m,4);
    digest(m->work->encoded,m->live->physical_bytes,m->encoded_sha256);
    m->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
#endif
}
#ifdef LN_N58_OS_MUTATION_GRANT
static bool predecessor_baseline(struct ln_n58_wal_mutate *m,const struct ln_n58_wal_mutate *previous){
    struct ln_n58_wal_publish *p=m->live;const struct ln_n58_wal_data *d=p->data;
    const struct ln_n58_wal_mutate_grant *g=&previous->grant;
    /* begin already checked the complete live BASE digest and canonical last
     * HEAD/lease and inventory. Reuse only the successful predecessor's exact
     * decoded view/work, sealed at admission and rechecked before its ACK.
     * The pins and INIT must still be the same inputs. No callback runs until
     * this copied work is captured into the new transaction's own grant. */
    if(!grant_current(previous)||d->base!=&previous->base||previous->base.wire!=p->snapshot||
       previous->base.bytes!=p->lease.snapshot_bytes||previous->base.policy!=&p->policy||
       previous->base.work!=&previous->work->baseline)return false;
    if(!matches_digest(&previous->base,sizeof(previous->base),g->baseline_view_sha256)||
       !matches_digest(&previous->work->baseline,sizeof(previous->work->baseline),g->baseline_work_sha256)||
       !matches_digest(d->pins,sizeof(*d->pins),g->pins_sha256)||!matches_digest(d->init,4096,p->policy.init_sha256))return false;
    m->work->baseline=previous->work->baseline;m->base=previous->base;
    m->base.work=&m->work->baseline;return true;
}
#endif
static bool begin(struct ln_n58_wal_mutate *m,struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_mutate *previous,uint32_t media_page,const uint8_t *payload,unsigned pages,struct ln_n58_wal_mutate_work *w,
    const uint32_t *scatter){
    bool continuation=previous!=0;
    if(!span(m,sizeof(*m))||!span(p,sizeof(*p))||((uintptr_t)m&3u)||((uintptr_t)p&7u)||((uintptr_t)w&31u)||
       m->active||m->unsafe_latched||!p->complete||p->active||p->error||p->unsafe_latched||p->baseline_merged||p->pending_head||p->head_failed||
       (continuation?!p->mutation_started:p->mutation_started)||
       p->phase!=LN_N58_WAL_PUBLISH_DONE||p->verified_leases!=7u||!p->writer->frozen||p->writer->active||
       p->writer->unsafe_latched||p->writer->source->active||p->writer->source->unsafe_latched||
       p->writer->source->epoch!=p->epoch||(continuation?m->epoch>p->epoch:m->epoch>=p->epoch)||!p->data->complete||p->data->active||
       p->data->error||p->data->unsafe_latched||p->data->epoch!=p->epoch||
       !pages||pages>LN_N58_WAL_RUN_PAGES||!span(payload,pages*4096u)||
       (!scatter&&(media_page>=p->policy.context.media_pages||pages>p->policy.context.media_pages-media_page)))return false;
    /* Sparse transactions are a separate fresh-lease owner. Copy and bind the
     * ordered logical vector before any callback; no contiguous range may
     * stand in for the holes. A completed sparse HEAD requires fresh recovery. */
    if(scatter){
        if(previous||((uintptr_t)scatter&3u)||!span(scatter,pages*sizeof(*scatter))||
           !separate(scatter,pages*sizeof(*scatter),m,sizeof(*m))||
           !separate(scatter,pages*sizeof(*scatter),w,sizeof(*w)))return false;
        for(unsigned n=0;n<pages;n++){
            if(scatter[n]>=p->policy.context.media_pages||
               scatter[n]>UINT32_MAX-p->policy.context.media_first_page)return false;
            for(unsigned j=0;j<n;j++)if(scatter[n]==scatter[j])return false;
        }
    }
    const struct ln_n58_wal_data *d=p->data;
    if(!d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||d->slots!=d->overlay.units*128u)return false;
    if(!ln_n58_wal_data_inventory_current(d))return false;
    uint32_t generation=continuation?p->head_generation+1u:1u;
    if(!generation||generation>=128u||p->parts>=128u-generation)return false;
    if(continuation){
        if(!span(previous,sizeof(*previous))||previous==m||previous!=p->head_owner||
           !previous->complete||previous->active||previous->unsafe_latched||previous->error||!previous->adopted||
           previous->live!=p||previous->epoch!=p->epoch||previous->verified!=7u||
           previous->phase!=LN_N58_WAL_PUBLISH_DONE||previous->generation!=p->head_generation||
           !span(previous->work,sizeof(*previous->work))||d->base!=&previous->base||d->overlay.wire!=previous->work->body||
           !separate(m,sizeof(*m),previous,sizeof(*previous))||!separate(w,sizeof(*w),previous,sizeof(*previous))||
           !separate(m,sizeof(*m),previous->work,sizeof(*previous->work))||
           !separate(w,sizeof(*w),previous->work,sizeof(*previous->work))||
           !separate(payload,pages*4096u,previous,sizeof(*previous))||!separate(payload,pages*4096u,previous->work,sizeof(*previous->work)))return false;
        struct ln_n58_wal_head head;
        if(!ln_n58_wal_matches(previous->work->head,4096,p->head_sha256)||!equal(p->head_sha256,previous->head_sha256,32)||
           !ln_n58_wal_head_decode(&p->policy,previous->work->lease,previous->work->head,&head)||
           head.generation!=p->head_generation||head.body_bytes!=d->overlay.bytes||
           !equal(previous->work->head+256,d->overlay.wire,d->overlay.bytes))return false;
        if(!ln_n58_wal_matches(previous->work->lease,4096,p->lease_sha256))return false;
    }else if(p->head_owner||p->head_generation)return false;
    const void *in[]={p,p->work,p->writer,p->writer->source,p->snapshot,d,d->base,d->base->wire,d->base->policy,
        d->base->work,d->pins,d->init,d->overlay.wire,d->entry,d->work,payload};
    const unsigned sizes[]={sizeof(*p),sizeof(*p->work),sizeof(*p->writer),sizeof(*p->writer->source),p->lease.snapshot_bytes,
        sizeof(*d),sizeof(*d->base),d->base->bytes,sizeof(*d->base->policy),sizeof(*d->base->work),sizeof(*d->pins),4096,
        d->overlay.bytes,d->slots*sizeof(*d->entry),sizeof(*d->work),pages*4096u};
    if(!separate(m,sizeof(*m),w,sizeof(*w)))return false;
    for(unsigned n=0;n<16;n++)if(!separate(m,sizeof(*m),in[n],sizes[n])||!separate(w,sizeof(*w),in[n],sizes[n]))return false;
    for(unsigned n=0;n<15;n++)if(!separate(payload,pages*4096u,in[n],sizes[n]))return false;
    if(scatter)for(unsigned n=0;n<16;n++)
        if(!separate(scatter,pages*sizeof(*scatter),in[n],sizes[n]))return false;
    if(!matches_digest(p->snapshot,p->lease.snapshot_bytes,p->lease.snapshot_sha256))return false;
    *m=(struct ln_n58_wal_mutate){.live=p,.work=w,.payload=payload,.epoch=p->epoch,.generation=generation,.previous=previous,
        .lpn=p->policy.context.media_first_page+media_page,.pages=pages};
#ifdef LN_N58_OS_MUTATION_GRANT
    if(continuation){if(!predecessor_baseline(m,previous))return false;}
    else
#endif
    if(!ln_n58_wal_baseline_decode(&p->policy,d->init,d->pins,p->snapshot,p->lease.snapshot_bytes,&w->baseline,&m->base))return false;
    if((continuation?d->overlay.sequence:m->base.overlay.sequence)>UINT32_MAX-1u-pages||m->base.overlay.units!=d->overlay.units)return false;
    uint32_t reserved[3];unsigned reserve;
    if(!ln_n58_wal_data_merge_reserves(d,reserved,&reserve))return false;
    for(unsigned u=0;u<m->base.overlay.units;u++){
        struct ln_n58_wal_data_unit expected;
        if(!ln_n58_wal_state_unit(continuation?&d->overlay:&m->base.overlay,u,w->units+u)||
           !ln_n58_wal_data_allocator_unit(d,u,&expected))return false;
        if(!equal(w->units+u,&expected,sizeof(expected))){
#ifdef LN_N58_OS_MUTATION_GRANT
            /* Only the first ordinary HEAD may settle the stale append in the
             * merged BASE. The allocator helper preserves tuple and membership
             * and normalizes only a readable, physically empty unit. */
            if(continuation||scatter||!p->adopted_merge||p->allocator_epoch!=p->epoch||
               d->physical_high_water[u]||d->high_water[u]||expected.phase!=LN_N58_WAL_DATA_ERASE||
               expected.append||!equal(w->units+u,d->unit+u,sizeof(expected)))return false;
            w->units[u]=expected;
#else
            return false;
#endif
        }
        unsigned append=d->physical_high_water[u];if(append<w->units[u].append)append=w->units[u].append;
        if(append>128u)return false;w->units[u].append=(uint8_t)append;
        if(append)w->units[u].phase=LN_N58_WAL_DATA_ACTIVE;
    }
    uint32_t first_sequence=continuation?d->overlay.sequence:m->base.overlay.sequence;
    uint32_t first_lpn=p->policy.context.media_first_page+media_page;
    for(unsigned n=0;n<pages;n++)m->plan[n].lpn=p->policy.context.media_first_page+(scatter?scatter[n]:media_page+n);
    for(unsigned i=0;i<d->slots;i++){
        uint32_t lpn=d->entry[i].lpn;
        bool replace=lpn>=first_lpn&&lpn-first_lpn<pages;
        if(scatter){
            replace=false;
            for(unsigned n=0;n<pages;n++)if(lpn==m->plan[n].lpn){replace=true;break;}
        }
        if(replace)w->units[i/128u].committed[(i%128u)>>3]&=(uint8_t)~(1u<<(i&7u));
    }
    for(unsigned n=0;n<pages;n++){
        unsigned target=m->base.overlay.units,blank_target=target,blank_units=0;
        for(unsigned u=0;u<m->base.overlay.units;u++){
            unsigned append=w->units[u].append;
            if(reserved[u>>5]&(1u<<(u&31u)))continue;
            if(!(d->unreadable[u>>5]&(1u<<(u&31u)))){
                if(!append){blank_units++;if(blank_target==m->base.overlay.units)blank_target=u;}
                else if(target==m->base.overlay.units&&append<128u)target=u;
            }
        }
        if(!blank_units)return false;
        if(target==m->base.overlay.units){if(blank_units<=1u||blank_target==m->base.overlay.units)return false;target=blank_target;}
        unsigned page=w->units[target].append;uint32_t lpn=m->plan[n].lpn;
        m->plan[n]=(struct ln_n58_wal_mutate_plan){lpn,first_sequence+n+1u,target,page};
        w->units[target].phase=LN_N58_WAL_DATA_ACTIVE;w->units[target].append=(uint8_t)(page+1u);
        w->units[target].committed[page>>3]|=(uint8_t)(1u<<(page&7u));
    }
    m->sequence=m->plan[pages-1u].sequence;
    struct ln_n58_wal_state state={.sequence=m->sequence,.units=m->base.overlay.units,.unit=w->units};
    for(unsigned n=0;n<32;n++)state.baseline_sha256[n]=m->base.mapping_sha256[n];
    unsigned bytes=ln_n58_wal_state_bytes(state.units);
    if(!ln_n58_wal_state_encode(&p->policy,d->pins,m->base.sequence,&state,w->body,bytes)||
       !ln_n58_wal_lease_encode(&p->policy,&p->lease,w->lease))return false;
    if(!ln_n58_wal_matches(w->lease,4096,p->lease_sha256))return false;
    struct ln_n58_wal_head head={.generation=generation,.body_bytes=bytes};
    for(unsigned n=0;n<32;n++)head.parent_sha256[n]=m->previous_sha256[n]=continuation?p->head_sha256[n]:p->lease.snapshot_sha256[n];
    if(!ln_n58_wal_head_encode(&p->policy,w->lease,&head,w->body,w->head))return false;
    m->lpn=m->plan[0].lpn;m->sequence=m->plan[0].sequence;m->unit=m->plan[0].unit;m->page=m->plan[0].page;
    if(!ln_n58_wal_media_encode(LN_N58_WAL_MEDIA_DATA,payload,m->lpn,m->sequence,p->physical_bytes,
        m->base.wire[80+w->units[m->unit].ce],w->encoded))return false;
    plan_digest(m,m->plan_sha256);
#ifdef LN_N58_OS_MUTATION_GRANT
    if(pages==1u)ln_n58_wal_seal(payload,4096u,m->payload_sha256);
#else
    ln_n58_wal_seal(payload,pages*4096u,m->payload_sha256);
#endif
    ln_n58_wal_seal(w->encoded,p->physical_bytes,m->encoded_sha256);ln_n58_wal_seal(w->head,4096,m->head_sha256);
#ifdef LN_N58_OS_MUTATION_GRANT
    if(!capture_grant(m))return false;
    frame_binding(m,m->frame_sha256);
#endif
    m->phase=LN_N58_WAL_PUBLISH_EMPTY;m->active=true;p->mutation_started=true;
    p->pending_head=m;
    p->writer->active=true;p->writer->source->active=true;return true;
}
bool ln_n58_wal_mutate_begin(struct ln_n58_wal_mutate *m,struct ln_n58_wal_publish *p,
    uint32_t media_page,const uint8_t *payload,struct ln_n58_wal_mutate_work *w){return begin(m,p,0,media_page,payload,1u,w,0);}
bool ln_n58_wal_mutate_continue(struct ln_n58_wal_mutate *m,const struct ln_n58_wal_mutate *previous,
    uint32_t media_page,const uint8_t *payload,struct ln_n58_wal_mutate_work *w){
    if(!span(previous,sizeof(*previous))||((uintptr_t)previous&3u)||!previous->live)return false;
    return begin(m,previous->live,previous,media_page,payload,1u,w,0);
}
bool ln_n58_wal_mutate_begin_many(struct ln_n58_wal_mutate *m,struct ln_n58_wal_publish *p,
    uint32_t page,const uint8_t *payload,unsigned pages,struct ln_n58_wal_mutate_work *w){return begin(m,p,0,page,payload,pages,w,0);}
bool ln_n58_wal_mutate_continue_many(struct ln_n58_wal_mutate *m,const struct ln_n58_wal_mutate *previous,
    uint32_t page,const uint8_t *payload,unsigned pages,struct ln_n58_wal_mutate_work *w){
    if(!span(previous,sizeof(*previous))||((uintptr_t)previous&3u)||!previous->live)return false;
    return begin(m,previous->live,previous,page,payload,pages,w,0);
}
bool ln_n58_wal_mutate_begin_scatter(struct ln_n58_wal_mutate *m,struct ln_n58_wal_publish *p,
    const uint32_t *pages,const uint8_t *payload,unsigned count,struct ln_n58_wal_mutate_work *w){
    return pages&&begin(m,p,0,0,payload,count,w,pages);
}
static bool prepare512(struct ln_n58_wal_mutate *m,struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_mutate *previous,struct ln_n58_wal_data *d,uint64_t sector,unsigned count,
    const uint8_t *source,uint8_t *payload,struct ln_n58_wal_mutate_work *w){
    if(!span(m,sizeof(*m))||!span(w,sizeof(*w))||!span(p,sizeof(*p))||!span(d,sizeof(*d))||
       !count||count>8u-(unsigned)(sector&7u)||!span(source,count*512u)||!span(payload,4096)||
       ((uintptr_t)m&3u)||((uintptr_t)p&7u)||((uintptr_t)d&3u)||((uintptr_t)w&31u)||
       m->active||m->unsafe_latched||!p->complete||p->active||p->error||p->unsafe_latched||
       p->pending_head||p->head_failed||d!=p->data||!d->complete||d->active||d->error||d->unsafe_latched||
       d->epoch!=p->epoch||sector/8u>=p->policy.context.media_pages||
       !span(p->writer,sizeof(*p->writer))||!span(d->source,sizeof(*d->source))||
       p->writer->source!=d->source||p->writer->active||p->writer->unsafe_latched||!p->writer->frozen||
       d->source->active||d->source->unsafe_latched||d->source->epoch!=p->epoch||
       !span(d->base,sizeof(*d->base))||!separate(source,count*512u,payload,4096))return false;
    if(previous){
        if(!span(previous,sizeof(*previous))||previous==m||previous!=p->head_owner||
           !previous->adopted||!previous->complete||previous->active||previous->error||previous->unsafe_latched||
           previous->live!=p||previous->epoch!=p->epoch||!p->mutation_started||
           !span(previous->work,sizeof(*previous->work))||
           !separate(payload,4096,previous,sizeof(*previous))||
           !separate(source,count*512u,previous,sizeof(*previous))||
           !separate(payload,4096,previous->work,sizeof(*previous->work))||
           !separate(source,count*512u,previous->work,sizeof(*previous->work)))return false;
    }else if(p->mutation_started||p->head_owner||p->head_generation)return false;
    uint32_t generation=p->head_generation+1u;
    if(!generation||generation>=128u||p->parts>=128u-generation)return false;
    const void *v[]={m,w,p,p->work,p->snapshot,p->writer,d,d->base,d->base->wire,d->base->policy,
        d->base->work,d->pins,d->init,d->overlay.wire,d->entry,d->work,d->source};
    const unsigned n[]={sizeof(*m),sizeof(*w),sizeof(*p),sizeof(*p->work),p->lease.snapshot_bytes,sizeof(*p->writer),
        sizeof(*d),sizeof(*d->base),d->base->bytes,sizeof(*d->base->policy),sizeof(*d->base->work),sizeof(*d->pins),
        4096,d->overlay.bytes,d->slots*sizeof(*d->entry),sizeof(*d->work),sizeof(*d->source)};
    for(unsigned j=0;j<17;j++)if(!separate(payload,4096,v[j],n[j])||!separate(source,count*512u,v[j],n[j]))return false;
    if(count!=8u&&!ln_n58_wal_data_read4096(d,p->epoch,(uint32_t)(sector/8u),payload))return false;
    unsigned offset=(unsigned)(sector&7u)*512u;
    for(unsigned j=0;j<count*512u;j++)payload[offset+j]=source[j];
    return begin(m,p,previous,(uint32_t)(sector/8u),payload,1u,w,0);
}
bool ln_n58_wal_mutate_begin512(struct ln_n58_wal_mutate *m,struct ln_n58_wal_publish *p,
    struct ln_n58_wal_data *d,uint64_t sector,unsigned count,const uint8_t *source,uint8_t *payload,
    struct ln_n58_wal_mutate_work *w){return prepare512(m,p,0,d,sector,count,source,payload,w);}
bool ln_n58_wal_mutate_continue512(struct ln_n58_wal_mutate *m,const struct ln_n58_wal_mutate *previous,
    struct ln_n58_wal_data *d,uint64_t sector,unsigned count,const uint8_t *source,uint8_t *payload,
    struct ln_n58_wal_mutate_work *w){
    if(!span(previous,sizeof(*previous))||((uintptr_t)previous&3u)||!previous->live)return false;
    return prepare512(m,previous->live,previous,d,sector,count,source,payload,w);
}
bool ln_n58_wal_mutate_step(struct ln_n58_wal_mutate *m,uint32_t epoch){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!m->active||m->epoch!=epoch)return false;
#ifdef LN_N58_OS_MUTATION_GRANT
    if(!grant_current(m)||!first_head_current(m))return refuse_grant(m);
#endif
    if(!source_current(m))return fail(m,1);
    struct ln_n58_wal_publish *p=m->live;struct ln_n58_wal_writer *io=p->writer;
    if(m->phase==LN_N58_WAL_PUBLISH_BASE_IDLE||m->phase==LN_N58_WAL_PUBLISH_FINAL_IDLE){
        if(!observed(m,io->idle(io->source->context)))return false;
        if(!retained(m))return fail(m,3);
        if(m->phase==LN_N58_WAL_PUBLISH_BASE_IDLE){
            if(m->at+1u<m->pages){
                m->at++;const struct ln_n58_wal_mutate_plan *at=m->plan+m->at;
                m->lpn=at->lpn;m->sequence=at->sequence;m->unit=at->unit;m->page=at->page;
#ifdef LN_N58_OS_MUTATION_GRANT
                return encode_granted(m);
#else
                if(!ln_n58_wal_media_encode(LN_N58_WAL_MEDIA_DATA,m->payload+m->at*4096u,m->lpn,m->sequence,p->physical_bytes,
                    m->base.wire[80+m->work->units[m->unit].ce],m->work->encoded))return fail(m,4);
                digest(m->work->encoded,p->physical_bytes,m->encoded_sha256);m->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
#endif
            }
            m->head_phase=true;m->member=0;return prepare_head(m);}
        if(m->verified!=7u)return fail(m,4);
        m->active=false;m->complete=true;m->phase=LN_N58_WAL_PUBLISH_DONE;io->active=false;io->source->active=false;return true;
    }
    unsigned ce;uint32_t row;
#ifdef LN_N58_OS_MUTATION_GRANT
    const struct ln_n58_wal_mutate_target *t=target(m);
    if(!t||!frame_binding(m,0))return fail(m,3);
    ce=t->ce;row=t->row;
    if(ln_n58_recovery_pins_protected(m->grant.pins,ce,row))return fail(m,3);
#else
    if(m->head_phase){
        if(m->member>=3u)return fail(m,4);
        const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[m->member];ce=u->ce;row=(uint32_t)u->block*128u+p->parts+m->generation;
    }else{ce=m->work->units[m->unit].ce;row=(uint32_t)m->work->units[m->unit].block*128u+m->page;}
#endif
    if(m->phase==LN_N58_WAL_PUBLISH_EMPTY){
#ifdef LN_N58_OS_MUTATION_GRANT
        enum ln_n58_read_role previous=ln_n58_current_read_role;ln_n58_current_read_role=LN_N58_READ_BLANK;
#endif
        enum ln_n58_recovery_read_result sample=io->source->read(io->source->context,ce,row,m->work->readback,p->physical_bytes);
#ifdef LN_N58_OS_MUTATION_GRANT
        ln_n58_current_read_role=previous;
#endif
        if(!observed(m,sample))return false;
        if(!ln_n58_wal_media_erased(m->work->readback,p->physical_bytes))return fail(m,5);
        m->phase=LN_N58_WAL_PUBLISH_PROGRAM;return true;
    }
    if(m->phase==LN_N58_WAL_PUBLISH_PROGRAM){
        if(!retained(m)||!ln_n58_wal_matches(m->work->encoded,p->physical_bytes,m->encoded_sha256))return fail(m,3);
#ifdef LN_N58_OS_MUTATION_GRANT
        bool first=m->head_phase&&!m->member;
#endif
#ifdef LN_N58_OS_MUTATION_GRANT
        const struct wal_data_readbacks pair={ce,row,m->work->encoded,p->physical_bytes};
        if(programming_data)return refuse_grant(m);
        if(!m->head_phase)programming_data=&pair;
#endif
        enum ln_n58_recovery_read_result written=io->program(io->source->context,ce,row,m->work->encoded,p->physical_bytes);
#ifdef LN_N58_OS_MUTATION_GRANT
        programming_data=0;
#endif
        if(!observed(m,written))return false;
#ifdef LN_N58_OS_MUTATION_GRANT
        if(first){
            if(!m->head_phase||m->member||m->verified||m->phase!=LN_N58_WAL_PUBLISH_PROGRAM)return refuse_grant(m);
            first_head_receipt(m,1u,m->first_head_receipt);
        }
#endif
        m->phase=LN_N58_WAL_PUBLISH_VERIFY;return true;
    }
    if(m->phase==LN_N58_WAL_PUBLISH_VERIFY){
#ifdef LN_N58_OS_MUTATION_GRANT
        enum ln_n58_read_role previous=ln_n58_current_read_role;ln_n58_current_read_role=LN_N58_READ_VERIFY;
#endif
        enum ln_n58_recovery_read_result sample=io->source->read(io->source->context,ce,row,m->work->readback,p->physical_bytes);
#ifdef LN_N58_OS_MUTATION_GRANT
        ln_n58_current_read_role=previous;
#endif
        if(!observed(m,sample))return false;
        if(!ln_n58_wal_matches(m->work->readback,p->physical_bytes,m->encoded_sha256)){
            /* A DATA read can contain a correctable bit even immediately
             * after program. Admit only one correction and exact full-page
             * equality with the SHA-fenced encoded source. HEADs stay pristine. */
            if(m->head_phase||ln_n58_wal_media_data_readback(m->work->readback,m->work->encoded,
                p->physical_bytes,
#ifdef LN_N58_OS_MUTATION_GRANT
                t->parity
#else
                m->base.wire[80+ce]
#endif
                )<0)return fail(m,5);
            if(!ln_n58_wal_matches(m->work->readback,p->physical_bytes,m->encoded_sha256))return fail(m,5);
#ifdef LN_N58_OS_MUTATION_GRANT
            /* target() bound this B1 plan to the exact bank and row. Retain
             * its physical unit until independent census or closed-group transfer. */
            if(!io->data_readback_corrected)
                for(unsigned n=0;n<3u;n++)io->readback_inverse[n]=UINT32_MAX;
            io->data_readback_corrected=true;
            if(m->unit>=p->data->overlay.units||m->unit>=80u||p->data->unit[m->unit].ce!=ce||
               (uint32_t)p->data->unit[m->unit].block*128u+m->page!=row)return refuse_grant(m);
            uint32_t bit=1u<<(m->unit%32u);
            if(io->readback_units[m->unit/32u]==~io->readback_inverse[m->unit/32u]){
                io->readback_units[m->unit/32u]|=bit;io->readback_inverse[m->unit/32u]&=~bit;
            }
#endif
        }
        if(!m->head_phase){m->phase=LN_N58_WAL_PUBLISH_BASE_IDLE;return true;}
#ifdef LN_N58_OS_MUTATION_GRANT
        if(!first_head_current(m))return refuse_grant(m);
        if(!m->member)first_head_receipt(m,2u,m->first_head_receipt);
#endif
        m->verified|=1u<<m->member;m->member++;
        if(m->member==3u){m->phase=LN_N58_WAL_PUBLISH_FINAL_IDLE;return true;}
        if(!retained(m))return fail(m,3);
        return prepare_head(m);
    }
    return fail(m,4);
}
bool ln_n58_wal_mutate_adopt(struct ln_n58_wal_mutate *m,struct ln_n58_wal_data *d){
#ifdef LN_N58_OS_MUTATION_GRANT
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!grant_current(m)||!first_head_current(m))return false;
    if(!matches_digest(&m->base,sizeof(m->base),m->grant.baseline_view_sha256)||
       !matches_digest(&m->work->baseline,sizeof(m->work->baseline),m->grant.baseline_work_sha256))return false;
#endif
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!m->complete||m->active||m->unsafe_latched||m->error||m->adopted||
       m->phase!=LN_N58_WAL_PUBLISH_DONE||m->verified!=7u||!span(m->live,sizeof(*m->live))||
       d!=m->live->data||!span(d,sizeof(*d))||!d->complete||d->active||d->unsafe_latched||d->error||
       d->epoch!=m->epoch||d->next!=d->slots||!d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||
       d->overlay.units>80u||d->slots!=d->overlay.units*128u||
       !span(d->entry,d->slots*sizeof(*d->entry))||!retained(m))return false;
    struct ln_n58_wal_publish *p=m->live;
    if(p->writer->active||p->writer->unsafe_latched||!p->writer->frozen||p->writer->source!=d->source||
       d->source->active||d->source->unsafe_latched||d->source->epoch!=m->epoch||
       p->writer->consumed_epoch!=m->epoch)return false;
    struct ln_n58_wal_head head;
    if(!ln_n58_wal_head_decode(&p->policy,m->work->lease,m->work->head,&head)||
       head.generation!=m->generation||head.body_bytes!=d->overlay.bytes||
       !equal(head.parent_sha256,m->previous_sha256,32)||
       !equal(m->work->head+256,m->work->body,head.body_bytes))return false;
    struct ln_n58_wal_data next=*d;
    if(!ln_n58_wal_data_inventory_current(d))return false;
    if(!ln_n58_wal_baseline_overlay(&m->base,d->pins,m->work->body,head.body_bytes,&next.overlay)||
       next.overlay.sequence!=m->sequence||next.overlay.units!=d->overlay.units||m->unit>=next.overlay.units||m->page>=128u)return false;
    next.base=&m->base;next.minimum=ln_read_le32(d->init+56);next.committed=0;

    for(unsigned unit=0;unit<next.overlay.units;unit++){
        if(!ln_n58_wal_state_unit(&next.overlay,unit,next.unit+unit)||
           !equal(next.unit+unit,m->work->units+unit,sizeof(next.unit[unit])))return false;
        next.high_water[unit]=next.unit[unit].append;
        for(unsigned n=0;n<m->pages;n++)if(unit==m->plan[n].unit&&next.physical_high_water[unit]<m->plan[n].page+1u)next.physical_high_water[unit]=m->plan[n].page+1u;
    }
#ifdef LN_N58_OS_MUTATION_GRANT
    /* The admission plan writes a contiguous logical range. Sort the
     * distinct physical targets once; every old slot is still checked
     * against the complete prospective HEAD bitmap before any index change.
     * Remember superseded slots during validation. Physical targets are
     * always overwritten when the new rows are installed. */
    uint32_t targets[LN_N58_WAL_RUN_PAGES],first=m->plan[0].lpn;
    if(first>UINT32_MAX-(m->pages-1u))return false;
    for(unsigned n=0;n<m->pages;n++){
        if(m->plan[n].lpn!=first+n||m->plan[n].unit>=next.overlay.units||m->plan[n].page>=128u)return false;
        uint32_t target=(m->plan[n].unit*128u+m->plan[n].page)*LN_N58_WAL_RUN_PAGES+n;
        unsigned at=n;
        while(at&&targets[at-1u]>target){targets[at]=targets[at-1u];at--;}
        targets[at]=target;
    }
    for(unsigned n=1;n<m->pages;n++)if(targets[n]/LN_N58_WAL_RUN_PAGES==targets[n-1u]/LN_N58_WAL_RUN_PAGES)return false;
    unsigned at=0,replaced_count=0;
    uint16_t replaced[LN_N58_WAL_RUN_PAGES];
    _Static_assert(LN_N58_WAL_DATA_SLOTS<=UINT16_MAX,"WAL slots must fit in the replacement list");
    for(unsigned slot=0;slot<d->slots;slot++){
        uint32_t lpn=d->entry[slot].lpn;
        if(at<m->pages&&slot==targets[at]/LN_N58_WAL_RUN_PAGES)lpn=m->plan[targets[at++]%LN_N58_WAL_RUN_PAGES].lpn;
        else if(lpn>=first&&lpn-first<m->pages){
            if(replaced_count<LN_N58_WAL_RUN_PAGES)replaced[replaced_count]=(uint16_t)slot;
            replaced_count++;
            lpn=UINT32_MAX;
        }
        bool committed=(next.unit[slot/128u].committed[(slot%128u)>>3]&(1u<<(slot&7u)))!=0;
        if(committed!=(lpn!=UINT32_MAX))return false;
        if(committed){
            if(lpn<p->policy.context.media_first_page||lpn-p->policy.context.media_first_page>=p->policy.context.media_pages)return false;
            next.committed++;
        }
    }
    if(at!=m->pages)return false;
    if(replaced_count<=LN_N58_WAL_RUN_PAGES){
        for(unsigned n=0;n<replaced_count;n++)d->entry[replaced[n]]=(struct ln_n58_wal_data_entry){.lpn=UINT32_MAX};
    }else{
        /* Duplicate old LPNs can exceed the bounded list. Clear them all. */
        for(unsigned slot=0;slot<d->slots;slot++){
            uint32_t lpn=d->entry[slot].lpn;
            if(lpn>=first&&lpn-first<m->pages)d->entry[slot]=(struct ln_n58_wal_data_entry){.lpn=UINT32_MAX};
        }
    }
    for(unsigned n=0;n<m->pages;n++){
        const struct ln_n58_wal_mutate_plan *plan=&m->plan[targets[n]%LN_N58_WAL_RUN_PAGES];
        d->entry[targets[n]/LN_N58_WAL_RUN_PAGES]=(struct ln_n58_wal_data_entry){.lpn=plan->lpn,.sequence=plan->sequence};
    }
#else
    /* Validate the complete prospective index against the committed body
     * before changing any mutable view or releasing the previous head. */
    for(unsigned slot=0;slot<d->slots;slot++){
        uint32_t lpn=d->entry[slot].lpn;bool target=false;
        for(unsigned n=0;n<m->pages;n++)if(slot==m->plan[n].unit*128u+m->plan[n].page){lpn=m->plan[n].lpn;target=true;break;}
        if(!target)for(unsigned n=0;n<m->pages;n++)if(lpn==m->plan[n].lpn){lpn=UINT32_MAX;break;}
        bool committed=(next.unit[slot/128u].committed[(slot%128u)>>3]&(1u<<(slot&7u)))!=0;
        if(committed!=(lpn!=UINT32_MAX))return false;
        if(committed){
            if(lpn<p->policy.context.media_first_page||lpn-p->policy.context.media_first_page>=p->policy.context.media_pages)return false;
            next.committed++;
        }
    }
    for(unsigned slot=0;slot<d->slots;slot++){
        bool target=false;
        for(unsigned n=0;n<m->pages;n++)if(slot==m->plan[n].unit*128u+m->plan[n].page){
            d->entry[slot]=(struct ln_n58_wal_data_entry){.lpn=m->plan[n].lpn,.sequence=m->plan[n].sequence};target=true;break;}
        if(!target)for(unsigned n=0;n<m->pages;n++)if(d->entry[slot].lpn==m->plan[n].lpn){
            d->entry[slot]=(struct ln_n58_wal_data_entry){.lpn=UINT32_MAX};break;}
    }
#endif
    for(unsigned n=0;n<32;n++)next.base_sha256[n]=p->lease.snapshot_sha256[n];
    digest(next.overlay.wire,next.overlay.bytes,next.overlay_sha256);
    ln_n58_wal_data_inventory_digest(&next,next.inventory_sha256);
    *d=next;p->head_owner=m;p->head_generation=m->generation;
    for(unsigned n=0;n<32;n++)p->head_sha256[n]=m->head_sha256[n];
    p->pending_head=0;m->adopted=true;return true;
}
