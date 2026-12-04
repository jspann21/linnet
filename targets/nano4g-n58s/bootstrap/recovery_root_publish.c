/* Original Root4 coordinator. Map barriers are separate from Root3 publication.
 * No native mutation/admission or unresolved OPEN-to-CLOSED transition exists. */
#include "recovery_root_publish.h"
#include "journal_plan.h"
#include "boot_page.h"
#include "boot/include/sha256.h"
#include "boot/include/linnet_bytes.h"
#include "native_wal_publish.h"
#include "native_wal_mount.h"
#include "native_wal_relocate_map.h"
static bool span(uintptr_t p,unsigned bytes){return p&&p<=UINTPTR_MAX-bytes;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(x,an)&&span(y,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static bool empty_claim(const uint8_t *p){
    unsigned any=0,different=0;for(unsigned n=0;n<32;n++){any|=p[n];different|=p[n]^255u;}
    return !any||!different;
}
static void hash(const uint8_t *data,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,data,n);ln_sha256_finish(&h,out);
}
static bool fail(struct ln_n58_recovery_root_publish *p,unsigned error){
    p->error=error;p->phase=LN_N58_ROOT_ACTION_FAILED;p->active=false;return false;
}
static bool same_mount(const struct ln_n58_recovery_root *,const struct ln_n58_recovery_root *);
static bool map_matches(const struct ln_n58_recovery_root_scan *,const struct ln_n58_recovery_scan *,
    const struct ln_n58_recovery_root *,unsigned,const struct ln_n58_recovery_root_publish *,const struct ln_n58_recovery_root_publish_work *);
static bool checkpoint_matches(const struct ln_n58_recovery_root_scan *,const struct ln_n58_recovery_checkpoint *,
    unsigned,const struct ln_n58_recovery_root_publish *,const struct ln_n58_recovery_root_publish_work *);
static bool prepare(struct ln_n58_recovery_root_publish *p){
    uint8_t digest[32];hash(p->work->canonical,4096,digest);
    if(!equal(digest,p->digest,32))return fail(p,LN_N58_ROOT_PUB_DATA);
    while(p->member<3u&&(!(p->required&(1u<<p->member))||(p->verified&(1u<<p->member))))p->member++;
    if(p->member==3u){p->phase=LN_N58_ROOT_ACTION_IDLE;p->ordinal=0;return true;}
    if(!ln_n58_recovery_root_frame_encode(p->work->canonical,p->member,p->work->frame,p->work->projection)||
       !ln_n58_boot_page_encode(p->work->frame,p->work->raw,p->desired.state.physical_bytes))return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    hash(p->work->raw,p->desired.state.physical_bytes,p->expected);
    if(p->source_page[p->member]){
        p->ordinal=p->source_page[p->member]-1u;p->phase=LN_N58_ROOT_ACTION_COPY;
    }else{
        p->ordinal=p->append[p->member];p->phase=LN_N58_ROOT_ACTION_EMPTY;
        if(p->ordinal>=p->capacity)return fail(p,LN_N58_ROOT_PUB_SPACE);
    }
    return true;
}
static bool root_publish_begin_internal(struct ln_n58_recovery_root_publish *p,const struct ln_n58_recovery_root_scan *s,
    const uint8_t *desired,const uint8_t *claim,unsigned tears,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *current_context,const struct ln_n58_context_scan *proposed_context,
    const struct ln_n58_recovery_checkpoint *checkpoint,struct ln_n58_recovery_root_publish_work *w,
    bool activation,const uint8_t *evidence,bool rebind){
    if(!separate(p,sizeof(*p),s,sizeof(*s))||!separate(p,sizeof(*p),w,sizeof(*w))||
       !separate(p,sizeof(*p),desired,4096)||!separate(p,sizeof(*p),claim,32)||
       !separate(s,sizeof(*s),w,sizeof(*w))||!separate(w,sizeof(*w),desired,4096)||
       !separate(w,sizeof(*w),claim,32)||(((uintptr_t)p|(uintptr_t)s)&7u)||((uintptr_t)w&31u)||
       p->active||p->unsafe_latched||empty_claim(claim))return false;
    if(maps&&(!separate(p,sizeof(*p),maps,sizeof(*maps))||!separate(w,sizeof(*w),maps,sizeof(*maps))||
       !separate(s,sizeof(*s),maps,sizeof(*maps))||((uintptr_t)maps&3u)))return false;
    if(checkpoint&&(!separate(p,sizeof(*p),checkpoint,sizeof(*checkpoint))||
       !separate(w,sizeof(*w),checkpoint,sizeof(*checkpoint))||
       !separate(s,sizeof(*s),checkpoint,sizeof(*checkpoint))||((uintptr_t)checkpoint&3u)))return false;
    const struct ln_n58_context_scan *contexts[]={current_context,proposed_context};
    for(unsigned n=0;n<2;n++)if(contexts[n]){
        const struct ln_n58_context_scan *c=contexts[n];
        if(!separate(p,sizeof(*p),c,sizeof(*c))||!separate(w,sizeof(*w),c,sizeof(*c))||
           !separate(s,sizeof(*s),c,sizeof(*c))||((uintptr_t)c&3u)||
           !separate(p,sizeof(*p),c->table,4096)||!separate(w,sizeof(*w),c->table,4096)||
           (maps&&(!separate(maps,sizeof(*maps),c,sizeof(*c))||
               !separate(maps->table,maps->reference.bytes,c->table,4096))))return false;
    }
    if(evidence&&(!separate(evidence,1024,p,sizeof(*p))||!separate(evidence,1024,w,sizeof(*w))||
       !separate(evidence,1024,s,sizeof(*s))||!separate(evidence,1024,desired,4096)||
       !proposed_context||!separate(evidence,1024,proposed_context->table,4096)))return false;
    if(p->sequence&&equal(p->claim,claim,32))return false; /* Fresh admission only. */
    *p=(struct ln_n58_recovery_root_publish){0};p->work=w;
    if(tears<1u||tears>125u||!s->complete||s->active||s->unsafe_latched||!s->epoch||
       s->epoch==UINT32_MAX||s->error||s->unreadable_mask||
       !s->capacity||s->capacity>126u||s->next!=3u*s->capacity||
       !s->latest_mask||(s->latest_mask&~7u)||
       (s->latest_pristine_mask&~s->latest_mask))return fail(p,LN_N58_ROOT_PUB_SOURCE);
    if(!ln_n58_recovery_root_decode(desired,&p->desired,w->projection)||
       !ln_n58_recovery_root_same_membership(&s->latest,&p->desired)||
       !ln_n58_recovery_root_encode(&s->latest,w->raw,w->projection))return fail(p,LN_N58_ROOT_PUB_SOURCE);
    uint8_t digest[32];hash(w->raw,4096,digest);
    if(!equal(digest,s->latest_digest,32)||s->capacity!=128u-(s->latest.state.apple_bytes+1535u)/1536u)
        return fail(p,LN_N58_ROOT_PUB_SOURCE);
    for(unsigned n=0;n<3;n++){
        if(s->high_water[n]>s->capacity||s->free_pages[n]!=s->capacity-s->high_water[n]||
           s->latest_page[n]>s->high_water[n]||
           ((s->latest_mask&(1u<<n))!=0)!=(s->latest_page[n]!=0))return fail(p,LN_N58_ROOT_PUB_SOURCE);
        p->append[n]=s->high_water[n];
    }
    hash(desired,4096,p->digest);
    bool same=equal(p->digest,s->latest_digest,32),semantic=equal(desired+820,w->raw+820,32);
    bool past=p->desired.state.generation<s->latest.state.generation&&semantic&&
        equal(p->desired.state.semantic_id,s->latest.state.semantic_id,32)&&p->desired.state.phase==LN_N58_JOURNAL_ROOT_STABLE;
    bool source_open=(s->latest.state.flags&LN_N58_JOURNAL_ROOT_OPEN)!=0,
        desired_open=(p->desired.state.flags&LN_N58_JOURNAL_ROOT_OPEN)!=0;
    if(evidence&&(source_open||!desired_open||s->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||
       p->desired.native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL))
        return fail(p,LN_N58_ROOT_PUB_TRANSITION);
    if(s->latest.native_ownership){
        unsigned old=s->latest.native_ownership,next=p->desired.native_ownership;
        /* No generic request can assert that the first NativeWAL lease has
         * completed. An explicit activation owner must prove that barrier. */
        if(next!=old&&!(activation&&old==LN_N58_RECOVERY_NATIVE_INITIAL&&next==LN_N58_RECOVERY_NATIVE_ACTIVE)&&
           !(old==LN_N58_RECOVERY_NATIVE_CLOSED&&next==LN_N58_RECOVERY_NATIVE_INITIAL)&&
           !(old==LN_N58_RECOVERY_NATIVE_ACTIVE&&next==LN_N58_RECOVERY_NATIVE_DRAIN))
            return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        if((old!=LN_N58_RECOVERY_NATIVE_ACTIVE||next!=LN_N58_RECOVERY_NATIVE_ACTIVE)&&
           !equal(desired+136,w->raw+136,168))
            return fail(p,LN_N58_ROOT_PUB_TRANSITION); /* No Boot/slot mutation before ACTIVE. */
    }
    if(rebind&&(!source_open||!desired_open||activation||evidence||checkpoint))
        return fail(p,LN_N58_ROOT_PUB_TRANSITION);
    if(source_open&&(!desired_open||(!rebind&&!same_mount(&s->latest,&p->desired))))
        return fail(p,LN_N58_ROOT_PUB_TRANSITION); /* Native epoch close owner is not implemented. */
    unsigned map_mask=(same||past)&&s->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT?
        (7u&~(1u<<s->latest.state.victim)):7u;
    if(source_open||desired_open){
        if(!map_matches(s,maps,source_open&&!rebind?&s->latest:&p->desired,map_mask,p,w))
            return fail(p,LN_N58_ROOT_PUB_SOURCE);
    }else if(maps)return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    if(source_open){
        if(!ln_n58_context_scan_matches(current_context,s,&s->latest,map_mask))return fail(p,LN_N58_ROOT_PUB_SOURCE);
    }else if(current_context)return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    if(desired_open){
        const struct ln_n58_recovery_root *target=(same||past)?&s->latest:&p->desired;
        if(!ln_n58_context_scan_matches(proposed_context,s,target,map_mask))return fail(p,LN_N58_ROOT_PUB_SOURCE);
        unsigned kind=ln_read_le32(proposed_context->table+20);
        if(p->desired.native_ownership){
            if((p->desired.native_ownership==LN_N58_RECOVERY_NATIVE_DRAIN)!=(kind==LN_N58_CONTEXT_DRAIN)||
               (!source_open&&!ln_n58_context_original_admission(&proposed_context->policy,
                   proposed_context->table,proposed_context->sha256)))
                return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }
        if(!source_open){
            if(kind!=LN_N58_CONTEXT_INIT)return fail(p,LN_N58_ROOT_PUB_TRANSITION);
            if(evidence){
                if(!equal(proposed_context->table+LN_N58_CONTEXT_ADMISSION_OFFSET,evidence,1024))
                    return fail(p,LN_N58_ROOT_PUB_TRANSITION);
            }else if(!equal(proposed_context->table+176,s->latest.state.context_sha256,32)||
               p->desired.state.control_usn!=s->latest.state.control_usn||
               p->desired.state.data_sequence!=s->latest.state.data_sequence||
               !equal((const uint8_t *)p->desired.state.controls,(const uint8_t *)s->latest.state.controls,6)||
               !equal((const uint8_t *)p->desired.state.vfl_sha256,(const uint8_t *)s->latest.state.vfl_sha256,128))
                return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }else if(!equal(s->latest.state.context_sha256,target->state.context_sha256,32)){
            if(s->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||target->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
               ln_read_le32(current_context->table+20)!=LN_N58_CONTEXT_INIT||kind!=LN_N58_CONTEXT_DRAIN)
                return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }else if(kind==LN_N58_CONTEXT_DRAIN&&!same&&!past&&!semantic)
            return fail(p,LN_N58_ROOT_PUB_TRANSITION); /* Frozen retirement phase. */
    }else if(proposed_context)return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    if(!source_open&&desired_open&&(s->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       p->desired.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       p->desired.state.mount_generation!=p->desired.state.generation))
        return fail(p,LN_N58_ROOT_PUB_TRANSITION);
    if(same||past){
        p->already_applied=true;p->desired=s->latest;
        for(unsigned n=0;n<4096;n++)w->canonical[n]=w->raw[n];
        for(unsigned n=0;n<32;n++)p->digest[n]=s->latest_digest[n];
        for(unsigned n=0;n<3;n++)if(s->latest_pristine_mask&(1u<<n))p->source_page[n]=s->latest_page[n];
    }else{
        if(desired_open&&!ln_n58_context_capacity(s->capacity,tears,p->desired.map.fragments))
            return fail(p,LN_N58_ROOT_PUB_SPACE);
        if(p->desired.state.generation!=s->latest.state.generation+1u||
           !equal(p->desired.state.previous_sha256,s->latest_digest,32)||s->latest_mask!=7u||
           s->latest_pristine_mask!=7u)
            return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        struct ln_n58_journal_plan plan;
        if(p->desired.state.phase==LN_N58_JOURNAL_ROOT_INTENT){
            if(s->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||!semantic||
               equal(p->desired.state.operation_id,s->latest.state.operation_id,32)||
               !ln_n58_journal_plan_map(s->capacity,s->free_pages,s->latest.state.generation,tears,
                   source_open?s->latest.map.fragments+3u:0u,0,false,&plan)||
               p->desired.state.victim!=plan.victim[0])return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }else if(s->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT){
            if(!semantic||!equal(p->desired.state.operation_id,s->latest.state.operation_id,32)||
               !checkpoint_matches(s,checkpoint,tears,p,w))return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }else{
            if(!equal(p->desired.state.operation_id,p->desired.state.semantic_id,32)||
               equal(p->desired.state.semantic_id,s->latest.state.semantic_id,32)||
               !ln_n58_journal_plan_map(s->capacity,s->free_pages,s->latest.state.generation,tears,
                   desired_open?p->desired.map.fragments+3u:0u,0,true,&plan))
                return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }
        for(unsigned n=0;n<4096;n++)w->canonical[n]=desired[n];
    }
    p->capacity=s->capacity;p->epoch=s->epoch;p->required=p->desired.state.phase==LN_N58_JOURNAL_ROOT_INTENT?
        (7u&~(1u<<p->desired.state.victim)):7u;
    for(unsigned n=0;n<3;n++)if((p->required&(1u<<n))&&!p->source_page[n]&&p->append[n]>=p->capacity)
        return fail(p,LN_N58_ROOT_PUB_SPACE);
    for(unsigned n=0;n<p->desired.state.physical_bytes;n++)w->raw[n]=255;
    hash(w->raw,p->desired.state.physical_bytes,p->erased);
    for(unsigned n=0;n<32;n++)p->claim[n]=claim[n];
    p->sequence=1;p->active=true;return prepare(p);
}
bool ln_n58_recovery_root_publish_begin(struct ln_n58_recovery_root_publish *p,const struct ln_n58_recovery_root_scan *s,
    const uint8_t *desired,const uint8_t *claim,unsigned tears,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *current,const struct ln_n58_context_scan *proposed,
    const struct ln_n58_recovery_checkpoint *checkpoint,struct ln_n58_recovery_root_publish_work *w){
    return root_publish_begin_internal(p,s,desired,claim,tears,maps,current,proposed,checkpoint,w,false,0,false);
}
bool ln_n58_recovery_root_publish_open_begin(struct ln_n58_recovery_root_publish *p,const struct ln_n58_recovery_root_scan *s,
    const uint8_t *desired,const uint8_t *claim,unsigned tears,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,struct ln_n58_recovery_root_publish_work *w,const uint8_t *evidence){
    return evidence&&root_publish_begin_internal(p,s,desired,claim,tears,maps,0,context,0,w,false,evidence,false);
}
bool ln_n58_recovery_root_activate_begin(struct ln_n58_recovery_root_publish *p,const struct ln_n58_recovery_root_scan *s,
    const uint8_t *desired,const uint8_t *claim,unsigned tears,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,const struct ln_n58_wal_publish *lease,
    struct ln_n58_recovery_root_publish_work *w){
    if(!span((uintptr_t)s,sizeof(*s))||!span((uintptr_t)lease,sizeof(*lease))||
       !span((uintptr_t)w,sizeof(*w))||!span((uintptr_t)desired,4096)||
       (((uintptr_t)s|(uintptr_t)lease)&7u)||((uintptr_t)w&31u)||
       s->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL||
       s->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||s->latest.state.generation>=UINT64_MAX-1u||
       !lease->complete||lease->active||lease->unsafe_latched||lease->error||
       lease->phase!=LN_N58_WAL_PUBLISH_DONE||lease->epoch!=s->epoch||
       lease->mutation_started||lease->reclamation_started||lease->data_reclamation_started||
       !lease->lease_phase||lease->verified_leases!=7u||
       !lease->parts||lease->parts!=ln_n58_wal_snapshot_parts(lease->lease.snapshot_bytes)||
       !span((uintptr_t)lease->snapshot,lease->lease.snapshot_bytes)||
       !span((uintptr_t)lease->writer,sizeof(*lease->writer))||
       !span((uintptr_t)lease->data,sizeof(*lease->data)))return false;
    const struct ln_n58_wal_writer *io=lease->writer;
    const struct ln_n58_wal_data *d=lease->data;
    if(!span((uintptr_t)io->source,sizeof(*io->source))||!io->frozen||io->active||io->unsafe_latched||
       io->source!=d->source||io->source->active||io->source->unsafe_latched||io->source->epoch!=s->epoch||
       io->consumed_epoch!=s->epoch||!d->complete||d->active||d->error||d->unsafe_latched||d->committed||
       d->epoch!=s->epoch||!d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||d->next!=d->slots||
       !d->overlay.units||d->overlay.units>80u||d->slots!=d->overlay.units*128u||
       d->overlay.bytes!=ln_n58_wal_state_bytes(d->overlay.units)||
       !span((uintptr_t)d->base,sizeof(*d->base))||!d->base->bytes||d->base->bytes>LN_N58_WAL_SNAPSHOT_MAX||
       (d->base->flags&LN_N58_WAL_BASELINE_CHANGED)||
       !ln_n58_wal_policy_valid(&lease->policy)||
       !equal(lease->policy.init_sha256,s->latest.state.context_sha256,32)||
       !ln_n58_context_original_admission(&lease->policy.context,d->init,lease->policy.init_sha256))return false;
    for(unsigned n=0;n<3;n++)if(lease->verified_base[n]!=lease->parts)return false;
    for(unsigned n=0;n<32;n++)if(lease->lease.parent_sha256[n])return false;
    /* The preparation workspace must never overwrite any retained lease,
     * source, original mapper state, context or caller input. */
    const void *inputs[]={p,s,desired,claim,maps,context,lease,io,io->source,d,d->base,d->base->wire,
        d->base->policy,d->base->work,d->pins,d->init,d->overlay.wire,d->entry,d->work,
        lease->snapshot,lease->work};
    const unsigned sizes[]={sizeof(*p),sizeof(*s),4096,32,maps?sizeof(*maps):0,context?sizeof(*context):0,
        sizeof(*lease),sizeof(*io),sizeof(*io->source),sizeof(*d),sizeof(*d->base),d->base->bytes,
        sizeof(*d->base->policy),sizeof(*d->base->work),sizeof(*d->pins),4096,d->overlay.bytes,
        d->slots*sizeof(*d->entry),sizeof(*d->work),lease->lease.snapshot_bytes,sizeof(*lease->work)};
    for(unsigned n=0;n<sizeof(inputs)/sizeof(inputs[0]);n++)
        if(!separate(w,sizeof(*w),inputs[n],sizes[n]))return false;
    if(!context||!separate(w,sizeof(*w),context->table,4096)||
       !maps||!separate(w,sizeof(*w),maps->table,maps->reference.bytes))return false;
    uint8_t sha[32];hash(lease->snapshot,lease->lease.snapshot_bytes,sha);
    if(!equal(sha,lease->lease.snapshot_sha256,32)||
       !ln_n58_wal_lease_encode(&lease->policy,&lease->lease,w->canonical))return false;
    hash(w->canonical,4096,sha);if(!equal(sha,lease->lease_sha256,32))return false;
    hash(d->base->wire,d->base->bytes,sha);if(!equal(sha,d->base_sha256,32))return false;
    hash(d->overlay.wire,d->overlay.bytes,sha);if(!equal(sha,d->overlay_sha256,32))return false;
    struct ln_n58_recovery_root next=s->latest;
    next.native_ownership=LN_N58_RECOVERY_NATIVE_ACTIVE;next.state.generation++;
    for(unsigned n=0;n<32;n++){
        next.state.previous_sha256[n]=s->latest_digest[n];
        next.state.operation_id[n]=next.state.semantic_id[n]=desired[756+n];
    }
    if(!ln_n58_recovery_root_encode(&next,w->canonical,w->projection)||!equal(w->canonical,desired,4096))return false;
    return root_publish_begin_internal(p,s,desired,claim,tears,maps,context,context,0,w,true,0,false);
}
bool ln_n58_recovery_root_activate_mount_begin(struct ln_n58_recovery_root_publish *p,
    const struct ln_n58_recovery_root_scan *s,const uint8_t *desired,const uint8_t *claim,
    unsigned tears,const struct ln_n58_recovery_scan *maps,const struct ln_n58_context_scan *context,
    struct ln_n58_wal_mount *m,struct ln_n58_recovery_root_publish_work *w){
    if(!span((uintptr_t)m,sizeof(*m))||((uintptr_t)m&3u)||
       ((uintptr_t)p&7u)||((uintptr_t)w&31u)||
       !separate(w,sizeof(*w),p,sizeof(*p))||
       !span((uintptr_t)maps,sizeof(*maps))||!span((uintptr_t)context,sizeof(*context))||
       !separate(w,sizeof(*w),maps,sizeof(*maps))||!separate(w,sizeof(*w),context,sizeof(*context))||
       !separate(w,sizeof(*w),maps->table,maps->reference.bytes)||
       !separate(w,sizeof(*w),context->table,4096)||
       !span((uintptr_t)m->work,sizeof(*m->work))||!span((uintptr_t)s,sizeof(*s))||
       ((uintptr_t)s&7u)||s->epoch!=m->epoch||s->latest.state.generation>=UINT64_MAX-1u||
       !separate(p,sizeof(*p),m,sizeof(*m))||!separate(w,sizeof(*w),m,sizeof(*m))||
       !separate(p,sizeof(*p),m->work,sizeof(*m->work))||!separate(w,sizeof(*w),m->work,sizeof(*m->work))||
       !separate(desired,4096,m->work,sizeof(*m->work))||!separate(claim,32,m->work,sizeof(*m->work))||
       !separate(w,sizeof(*w),s,sizeof(*s))||!separate(w,sizeof(*w),desired,4096)||
       !separate(w,sizeof(*w),claim,32)||!span((uintptr_t)m->root,sizeof(*m->root))||
       !separate(w,sizeof(*w),m->root,sizeof(*m->root))||
       !separate(w,sizeof(*w),m->init,4096)||!separate(w,sizeof(*w),m->map,m->map_bytes)||
       !span((uintptr_t)m->source,sizeof(*m->source))||
       !separate(w,sizeof(*w),m->source,sizeof(*m->source))||
       !ln_n58_wal_mount_initial_activation(m,m->epoch)||
       !ln_n58_recovery_root_encode(&s->latest,w->canonical,w->projection))return false;
    uint8_t sha[32];hash(w->canonical,4096,sha);
    if(!equal(sha,m->root_sha256,32)||!equal(sha,s->latest_digest,32))return false;
    struct ln_n58_recovery_root next=s->latest;
    next.native_ownership=LN_N58_RECOVERY_NATIVE_ACTIVE;next.state.generation++;
    for(unsigned n=0;n<32;n++){
        next.state.previous_sha256[n]=s->latest_digest[n];
        next.state.operation_id[n]=next.state.semantic_id[n]=desired[756+n];
    }
    if(!ln_n58_recovery_root_encode(&next,w->canonical,w->projection)||!equal(w->canonical,desired,4096))return false;
    return root_publish_begin_internal(p,s,desired,claim,tears,maps,context,context,0,w,true,0,false);
}
bool ln_n58_recovery_root_rebind_begin(struct ln_n58_recovery_root_publish *p,
    const struct ln_n58_recovery_root_scan *s,const uint8_t *desired,const uint8_t *claim,unsigned tears,
    const struct ln_n58_recovery_scan *old_maps,const struct ln_n58_recovery_scan *new_maps,
    const struct ln_n58_context_scan *context,const struct ln_n58_relocate_map *capture,
    struct ln_n58_recovery_root_publish_work *w){
    if(!span((uintptr_t)p,sizeof(*p))||!span((uintptr_t)s,sizeof(*s))||
       !span((uintptr_t)w,sizeof(*w))||!span((uintptr_t)desired,4096u)||
       !span((uintptr_t)claim,32u)||!span((uintptr_t)capture,sizeof(*capture))||
       !span((uintptr_t)old_maps,sizeof(*old_maps))||!span((uintptr_t)new_maps,sizeof(*new_maps))||
       !span((uintptr_t)context,sizeof(*context))||(((uintptr_t)s|(uintptr_t)p)&7u)||
       ((uintptr_t)w&31u)||!separate(w,sizeof(*w),s,sizeof(*s))||
       !separate(w,sizeof(*w),p,sizeof(*p))||!separate(w,sizeof(*w),desired,4096u)||
       !separate(w,sizeof(*w),capture,sizeof(*capture))||!separate(w,sizeof(*w),claim,32u)||
       !separate(w,sizeof(*w),old_maps,sizeof(*old_maps))||!separate(w,sizeof(*w),new_maps,sizeof(*new_maps))||
       !separate(w,sizeof(*w),context,sizeof(*context))||
       !separate(w,sizeof(*w),old_maps->table,old_maps->reference.bytes)||
       !separate(w,sizeof(*w),new_maps->table,new_maps->reference.bytes)||
       !separate(w,sizeof(*w),context->table,4096u)||
       !ln_n58_relocate_map_valid(capture)||
       !equal(capture->root_sha256,s->latest_digest,32u)||s->epoch<capture->epoch||
       s->epoch-capture->epoch>1u||s->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
       s->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||s->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       s->latest_mask!=7u||s->latest_pristine_mask!=7u||s->latest.state.generation>=UINT64_MAX-1u||
       !ln_n58_recovery_scan_matches(old_maps,s,&s->latest,7u))return false;
    const struct ln_n58_wal_mount *m=capture->mount;
    const void *in[]={capture,capture->io,m,m->work,m->root,m->source,m->init,m->map,
        capture->files,capture->files->adapter};
    const unsigned sizes[]={sizeof(*capture),sizeof(*capture->io),sizeof(*m),sizeof(*m->work),sizeof(*m->root),
        sizeof(*m->source),4096u,m->map_bytes,sizeof(*capture->files),sizeof(*capture->files->adapter)};
    for(unsigned n=0;n<sizeof(in)/sizeof(in[0]);n++)
        if(!separate(p,sizeof(*p),in[n],sizes[n])||!separate(w,sizeof(*w),in[n],sizes[n]))return false;
    struct ln_n58_recovery_root next;
    if(!ln_n58_recovery_root_decode(desired,&next,w->projection)||
       next.state.generation!=s->latest.state.generation+1u||
       !equal(next.state.previous_sha256,s->latest_digest,32u)||
       next.map.bytes!=capture->reference.bytes||next.map.fragments!=capture->reference.fragments||
       !equal(next.map.sha256,capture->reference.sha256,32u)||
       equal(next.map.sha256,s->latest.map.sha256,32u)||
       !ln_n58_recovery_scan_matches(new_maps,s,&next,7u)||
       !equal(new_maps->table,capture->table,capture->bytes))return false;
    /* Prove a byte-exact source clone after normalizing ONLY the permitted
     * map reference and next-generation operation linkage. Boot, slots, INIT,
     * controls, ownership, membership and mount nonce cannot change here. */
    next.map=s->latest.map;next.state.generation=s->latest.state.generation;
    for(unsigned n=0;n<32u;n++){
        next.state.previous_sha256[n]=s->latest.state.previous_sha256[n];
        next.state.operation_id[n]=s->latest.state.operation_id[n];
        next.state.semantic_id[n]=s->latest.state.semantic_id[n];
    }
    if(!ln_n58_recovery_root_encode(&next,w->raw,w->projection))return false;
    uint8_t digest[32];hash(w->raw,4096u,digest);if(!equal(digest,s->latest_digest,32u))return false;
    return root_publish_begin_internal(p,s,desired,claim,tears,new_maps,context,context,0,w,false,0,true);
}
bool ln_n58_recovery_root_publish_action(const struct ln_n58_recovery_root_publish *p,struct ln_n58_root_action *out){
    if(!span((uintptr_t)p,sizeof(*p))||((uintptr_t)p&7u))return false;
    if(!separate(p,sizeof(*p),out,sizeof(*out))||((uintptr_t)p&7u)||((uintptr_t)out&3u)||!p->sequence||
       !separate(p->work,sizeof(*p->work),out,sizeof(*out)))return false;
    *out=(struct ln_n58_root_action){.kind=p->phase,.sequence=p->sequence,.member=p->member,
        .ordinal=p->ordinal,.physical_bytes=p->desired.state.physical_bytes};
    for(unsigned n=0;n<32;n++){out->claim[n]=p->claim[n];out->physical_sha256[n]=p->phase==LN_N58_ROOT_ACTION_EMPTY?p->erased[n]:p->expected[n];}
    return true;
}
bool ln_n58_recovery_root_publish_observe(struct ln_n58_recovery_root_publish *p,const struct ln_n58_root_event *e){
    if(!span((uintptr_t)p,sizeof(*p))||((uintptr_t)p&7u))return false;
    if(!separate(p,sizeof(*p),e,sizeof(*e))||((uintptr_t)p&7u)||((uintptr_t)e&3u)||!p->active||
       !span((uintptr_t)p->work,sizeof(*p->work))||!separate(p->work,sizeof(*p->work),e,sizeof(*e)))return false;
    if(e->sequence!=p->sequence||e->member!=p->member||e->ordinal!=p->ordinal||
       e->physical_bytes!=p->desired.state.physical_bytes||!equal(e->claim,p->claim,32))return false;
    if(e->status==LN_N58_ROOT_OBS_UNCERTAIN){p->unsafe_latched=true;return fail(p,LN_N58_ROOT_PUB_UNCERTAIN);}
    if(e->status==LN_N58_ROOT_OBS_FAILED)return fail(p,LN_N58_ROOT_PUB_IO);
    if(p->sequence==UINT32_MAX)return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    switch(p->phase){
    case LN_N58_ROOT_ACTION_EMPTY:
        if(e->status!=LN_N58_ROOT_OBS_RAW_FF||!equal(e->physical_sha256,p->erased,32))return fail(p,LN_N58_ROOT_PUB_DATA);
        p->phase=LN_N58_ROOT_ACTION_PROGRAM;break;
    case LN_N58_ROOT_ACTION_PROGRAM:
        if(e->status!=LN_N58_ROOT_OBS_PROGRAM)return fail(p,LN_N58_ROOT_PUB_IO);
        p->phase=LN_N58_ROOT_ACTION_VERIFY;break;
    case LN_N58_ROOT_ACTION_COPY:case LN_N58_ROOT_ACTION_VERIFY:
        if(e->status!=LN_N58_ROOT_OBS_READ||!equal(e->physical_sha256,p->expected,32))return fail(p,LN_N58_ROOT_PUB_DATA);
        p->verified|=1u<<p->member;p->member++;if(!prepare(p))return false;break;
    case LN_N58_ROOT_ACTION_IDLE:
        if(e->status!=LN_N58_ROOT_OBS_IDLE||p->verified!=p->required)return fail(p,LN_N58_ROOT_PUB_IO);
        {uint8_t digest[32];hash(p->work->canonical,4096,digest);
         if(!equal(digest,p->digest,32))return fail(p,LN_N58_ROOT_PUB_DATA);}
        p->phase=LN_N58_ROOT_ACTION_DONE;p->active=false;break;
    default:return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    }
    p->sequence++;return true;
}
static bool same_mount(const struct ln_n58_recovery_root *a,const struct ln_n58_recovery_root *b){
    return a->state.flags==b->state.flags&&a->state.mount_generation==b->state.mount_generation&&
        equal(a->state.mount_nonce,b->state.mount_nonce,32)&&a->map_schema==b->map_schema&&
        a->map.bytes==b->map.bytes&&a->map.fragments==b->map.fragments&&equal(a->map.sha256,b->map.sha256,32);
}
static bool policy_matches(const struct ln_n58_recovery_policy *p,const struct ln_n58_recovery_root *r){
    return p->banks==4u&&p->blocks==r->state.physical_blocks&&p->image_bytes==r->recovery_bytes&&
        p->wal_abi==r->wal_abi&&equal(p->installation_id,r->state.installation_id,32)&&
        equal(p->mount_nonce,r->state.mount_nonce,32)&&equal(p->image_sha256,r->recovery_sha256,32);
}
static bool reference_matches(const struct ln_n58_recovery_reference *a,const struct ln_n58_recovery_reference *b){
    return a->bytes==b->bytes&&a->fragments==b->fragments&&equal(a->sha256,b->sha256,32);
}
static bool map_matches(const struct ln_n58_recovery_root_scan *s,const struct ln_n58_recovery_scan *m,
    const struct ln_n58_recovery_root *r,unsigned mask,const struct ln_n58_recovery_root_publish *p,
    const struct ln_n58_recovery_root_publish_work *w){
    return m&&ln_n58_recovery_scan_matches(m,s,r,mask)&&
        separate(m->table,m->reference.bytes,p,sizeof(*p))&&separate(m->table,m->reference.bytes,w,sizeof(*w));
}
static bool checkpoint_matches(const struct ln_n58_recovery_root_scan *s,const struct ln_n58_recovery_checkpoint *a,
    unsigned tears,const struct ln_n58_recovery_root_publish *p,const struct ln_n58_recovery_root_publish_work *w){
    if(!a||!span((uintptr_t)a,sizeof(*a))||((uintptr_t)a&3u)||!a->complete||a->active||a->error||a->unsafe_latched||
       !a->epoch||a->epoch>s->epoch||a->capacity!=s->capacity||a->next!=s->capacity||
       a->victim!=s->latest.state.victim||!equal(a->head_sha256,s->latest_digest,32)||
       !a->checkpoint_page||a->checkpoint_page>s->high_water[a->victim]||
       a->checkpoint_page!=s->latest_page[a->victim]||a->high_water!=s->high_water[a->victim])return false;
    unsigned cost=tears+1u,fragments=s->latest.state.flags?s->latest.map.fragments+3u:0u;
    unsigned all=(1u<<fragments)-1u;
    if(a->record_attempts!=cost||a->attempt_limit!=(fragments+1u)*cost||
       a->checkpoint_page>a->attempt_limit||a->high_water-a->checkpoint_page>=cost||
       a->fragments!=all||a->pristine!=all||
       a->remaining_close_attempts!=cost-(a->high_water-a->checkpoint_page))return false;
    if(fragments){
        if(!policy_matches(&a->policy,&s->latest)||!reference_matches(&a->reference,&s->latest.map)||
           !separate(a->table,a->reference.bytes,p,sizeof(*p))||!separate(a->table,a->reference.bytes,w,sizeof(*w))||
           !separate(a->table,a->reference.bytes,s,sizeof(*s))||!separate(a->table,a->reference.bytes,a,sizeof(*a))||
           !ln_n58_recovery_map_validate(&a->policy,a->table,a->reference.bytes,s->latest.map.sha256)||
           !separate(a->context,4096,p,sizeof(*p))||!separate(a->context,4096,w,sizeof(*w))||
           !separate(a->context,4096,s,sizeof(*s))||!separate(a->context,4096,a,sizeof(*a))||
           !ln_n58_context_validate(&a->context_policy,a->context,s->latest.state.context_sha256)||
           !equal(a->context_sha256,s->latest.state.context_sha256,32))return false;
    }else{
        if(a->table||a->reference.bytes||a->reference.fragments||a->context)return false;
        for(unsigned n=0;n<32;n++)if(a->reference.sha256[n])return false;
    }
    for(unsigned n=0;n<3;n++){
        unsigned remaining=a->remaining_close_attempts;
        if(n!=a->victim){
            unsigned spent=s->high_water[n]-s->latest_page[n];
            if(spent>=cost)return false;
            remaining=cost-spent;
        }
        if(s->free_pages[n]<remaining)return false;
    }
    return true;
}
