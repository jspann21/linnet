#include "native_wal_publish.h"
#include "native_wal_media.h"
#include "native_wal_merge.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include "native_wal_verify.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
#ifdef LN_N58_OS_PUBLICATION_SOURCE
static unsigned fragment_bytes(const struct ln_n58_wal_publish *p){
    unsigned left=p->lease.snapshot_bytes-p->index*LN_N58_WAL_SNAPSHOT_DATA;
    return left<LN_N58_WAL_SNAPSHOT_DATA?left:LN_N58_WAL_SNAPSHOT_DATA;
}
static bool capture_publication(struct ln_n58_wal_publish *p){
    struct ln_n58_wal_publication_source *g=&p->publication_source;
    if(!p->parts||p->parts>LN_N58_WAL_SNAPSHOT_PARTS||
       p->parts!=ln_n58_wal_snapshot_parts(p->lease.snapshot_bytes))return false;
    g->self=p;g->work=p->work;g->data=p->data;g->writer=p->writer;g->source=p->writer->source;
    g->context=g->source->context;g->read=g->source->read;
    g->program=g->writer->program;g->idle=g->writer->idle;g->erase=g->writer->erase;
    g->snapshot=p->snapshot;g->lease=p->lease;g->epoch=p->epoch;g->parts=p->parts;g->physical_bytes=p->physical_bytes;
    for(unsigned n=0;n<32u;n++)g->lease_sha256[n]=p->lease_sha256[n];
    digest((const uint8_t *)&p->policy,sizeof(p->policy),g->policy_sha256);
    for(unsigned n=0;n<3u;n++){
        unsigned unit=g->lease.members[n];if(unit>=p->policy.units||p->policy.unit[unit].ce>=4u)return false;
    }
    /* The fragment digests and independent complete digest consume the same
     * private staging bytes. A short final fragment includes no padding. */
    struct ln_sha256 full;ln_sha256_init(&full);unsigned at=0;
    for(unsigned n=0;n<g->parts;n++){
        unsigned count=g->lease.snapshot_bytes-at;
        if(count>LN_N58_WAL_SNAPSHOT_DATA)count=LN_N58_WAL_SNAPSHOT_DATA;
        for(unsigned j=0;j<count;j++)p->work->frame[j]=p->snapshot[at+j];
        if(!n){
            if(count<84u||ln_read_le32(p->work->frame+28)!=g->physical_bytes)return false;
            for(unsigned m=0;m<3u;m++){
                unsigned ce=p->policy.unit[g->lease.members[m]].ce;
                g->parity[m]=p->work->frame[80u+ce];
                if((g->parity[m]!=13u&&g->parity[m]!=26u)||g->parity[m]!=p->data->base->wire[80u+ce])return false;
            }
        }
        digest(p->work->frame,count,g->fragment[n]);ln_sha256_update(&full,p->work->frame,count);at+=count;
    }
    uint8_t sha[32];ln_sha256_finish(&full,sha);
    if(at!=g->lease.snapshot_bytes||!equal(sha,g->lease.snapshot_sha256,32))return false;
    digest((const uint8_t *)g,sizeof(*g),p->source_sha256);return true;
}
static bool publication_current(const struct ln_n58_wal_publish *p){
    const struct ln_n58_wal_publication_source *g=&p->publication_source;
    if(!ln_n58_wal_matches(g,sizeof(*g),p->source_sha256)||g->self!=p||g->work!=p->work||g->data!=p->data||
       g->writer!=p->writer||g->source!=g->writer->source||g->snapshot!=p->snapshot||
       g->context!=g->source->context||g->read!=g->source->read||g->program!=g->writer->program||
       g->idle!=g->writer->idle||g->erase!=g->writer->erase||
       g->epoch!=p->epoch||g->parts!=p->parts||g->physical_bytes!=p->physical_bytes||
       !equal(&g->lease,&p->lease,sizeof(g->lease))||!equal(g->lease_sha256,p->lease_sha256,32))return false;
    return ln_n58_wal_matches(&p->policy,sizeof(p->policy),g->policy_sha256);
}
bool ln_n58_wal_publish_lease_current(const struct ln_n58_wal_publish *p){
    return span(p,sizeof(*p))&&!((uintptr_t)p&7u)&&p->complete&&!p->active&&!p->error&&
        !p->unsafe_latched&&p->phase==LN_N58_WAL_PUBLISH_DONE&&p->verified_leases==7u&&
        publication_current(p);
}
bool ln_n58_wal_publish_resume_merge(struct ln_n58_wal_publish *p){
    if(!p||!p->baseline_merged||p->adopted_merge||p->active||!p->complete||p->unsafe_latched||p->error||
       p->phase!=LN_N58_WAL_PUBLISH_DONE||p->verified_leases!=7u||p->mutation_started||p->head_generation||
       p->reclamation_started||p->data_reclamation_started||!p->parts||p->verified_base[0]!=p->parts||
       p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||p->epoch>=UINT32_MAX-1u||
       p->data->epoch!=p->epoch+1u||p->data->source!=p->writer->source||
       p->writer->source->epoch!=p->data->epoch||p->writer->consumed_epoch!=p->data->epoch||
       p->data->base->wire!=p->snapshot||!equal(p->lease.snapshot_sha256,p->data->base_sha256,32)||
       !ln_n58_wal_matches(&p->publication_source,sizeof(p->publication_source),p->source_sha256))return false;
    p->epoch=p->data->epoch;p->baseline_merged=false;p->adopted_merge=true;
    return capture_publication(p)&&ln_n58_wal_publish_lease_current(p);
}
static bool fragment_current(const struct ln_n58_wal_publish *p,const uint8_t *bytes){
    if(p->index>=p->parts)return false;
    return ln_n58_wal_matches(bytes,fragment_bytes(p),p->publication_source.fragment[p->index]);
}
static void prepared_digest(const struct ln_n58_wal_publish *p,uint8_t out[32]){
    const uint32_t cursor[]={p->member,p->index,p->lease_phase};
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p->source_sha256,32);
    ln_sha256_update(&h,(const uint8_t *)cursor,sizeof(cursor));ln_sha256_update(&h,p->encoded_sha256,32);
    ln_sha256_finish(&h,out);
}
static bool prepared_current(const struct ln_n58_wal_publish *p){
    if(p->member>=3u||p->index>=(p->lease_phase?1u:p->parts))return false;
    uint8_t sha[32];prepared_digest(p,sha);return equal(sha,p->prepared_sha256,32);
}
static bool refuse_source(struct ln_n58_wal_publish *p){
    p->failed_phase=(uint8_t)p->phase;p->error=3;p->active=p->complete=false;p->phase=LN_N58_WAL_PUBLISH_FAILED;return false;
}
#endif
static bool fail(struct ln_n58_wal_publish *p,unsigned error){
    p->failed_phase=(uint8_t)p->phase;
    p->error=error;p->active=p->complete=false;p->phase=LN_N58_WAL_PUBLISH_FAILED;
    p->writer->active=false;p->writer->source->active=false;return false;
}
static bool source_current(struct ln_n58_wal_publish *p){
    struct ln_n58_wal_writer *w=p->writer;
    if(w->source->epoch==p->epoch&&w->source->active&&!w->source->unsafe_latched&&w->active&&w->frozen&&!w->unsafe_latched)return true;
    p->unsafe_latched=w->unsafe_latched=w->source->unsafe_latched=true;return false;
}
static bool observed(struct ln_n58_wal_publish *p,enum ln_n58_recovery_read_result result){
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    if(!publication_current(p))return refuse_source(p);
    if((p->phase==LN_N58_WAL_PUBLISH_EMPTY||p->phase==LN_N58_WAL_PUBLISH_PROGRAM||p->phase==LN_N58_WAL_PUBLISH_VERIFY)&&
       !prepared_current(p))return refuse_source(p);
#endif
    if(!source_current(p))return fail(p,1);
    if(result==LN_N58_RECOVERY_READ_IDLE)return true;
    if(result!=LN_N58_RECOVERY_READ_FAILED){
        p->unsafe_latched=p->writer->unsafe_latched=p->writer->source->unsafe_latched=true;
        return fail(p,1);
    }
    return fail(p,2);
}
static bool snapshot_current(struct ln_n58_wal_publish *p){
    return ln_n58_wal_matches(p->snapshot,p->lease.snapshot_bytes,p->lease.snapshot_sha256);
}
static bool prepare(struct ln_n58_wal_publish *p){
    if(p->lease_phase){
        if(!snapshot_current(p))return fail(p,3);
        if(!ln_n58_wal_lease_encode(&p->policy,&p->lease,p->work->frame))return fail(p,4);
#ifdef LN_N58_OS_PUBLICATION_SOURCE
        uint8_t sha[32];digest(p->work->frame,4096,sha);
        if(!equal(sha,p->lease_sha256,32))return fail(p,3);
#endif
    }else{
#ifdef LN_N58_OS_PUBLICATION_SOURCE
        if(p->index>=p->parts||!ln_n58_wal_snapshot_encode_digest(&p->policy,p->snapshot,p->lease.snapshot_bytes,
            p->index,p->lease.snapshot_sha256,p->work->frame)||!fragment_current(p,p->work->frame+160u))return fail(p,3);
#else
        /* The encoder freshly hashes the complete snapshot into this frame.
         * Use that same-call result for the retained-source check; no callback
         * or physical operation separates the two. PROGRAM/IDLE recheck it. */
        if(!ln_n58_wal_snapshot_encode(&p->policy,p->snapshot,p->lease.snapshot_bytes,p->index,p->work->frame))return fail(p,4);
        if(!equal(p->work->frame+32,p->lease.snapshot_sha256,32))return fail(p,3);
#endif
    }
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    unsigned parity=p->publication_source.parity[p->member];
#else
    unsigned ce=p->policy.unit[p->lease.members[p->member]].ce;
    unsigned parity=p->data->base->wire[80+ce];
#endif
    if(!ln_n58_wal_media_encode(p->lease_phase?LN_N58_WAL_MEDIA_LEASE:LN_N58_WAL_MEDIA_SNAPSHOT,
        p->work->frame,0,0,p->physical_bytes,parity,p->work->encoded))return fail(p,4);
    ln_n58_wal_seal(p->work->encoded,p->physical_bytes,p->encoded_sha256);
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    prepared_digest(p,p->prepared_sha256);
#endif
    p->phase=LN_N58_WAL_PUBLISH_EMPTY;return true;
}
static bool choose_members(const struct ln_n58_wal_scan *s,const struct ln_n58_recovery_pins *pins,
    struct ln_n58_wal_lease *lease){
    /* INIT sorts units by chip and block. Rotate within each chip, and rotate
     * the omitted chip when all four are eligible. The lease number survives
     * cold recovery and already reserves numbers seen in single-copy orphans. */
    uint32_t rotation=(uint32_t)(lease->number-1u);
    unsigned step=rotation&3u,preferred=(rotation>>2)+step;
    unsigned candidate[4],available=0;
    for(unsigned ce=0;ce<4;ce++)candidate[ce]=s->policy.units;
    for(unsigned first=0;first<s->policy.units;){
        unsigned ce=s->policy.unit[first].ce,end=first+1u;
        while(end<s->policy.units&&s->policy.unit[end].ce==ce)end++;
        unsigned count=end-first,unit=first+preferred%count;
        for(unsigned tried=0;tried<count;tried++){
            const struct ln_n58_wal_unit *u=s->policy.unit+unit;
            const uint16_t *active=s->selected.lease.members;
            bool in_use=s->result==LN_N58_WAL_SCAN_SELECTED&&
                (active[0]==unit||active[1]==unit||active[2]==unit);
            if(!in_use&&!s->high_water[unit]&&!(s->unreadable[unit>>5]&(1u<<(unit&31u)))&&
               !(lease->retired[unit>>3]&(1u<<(unit&7u)))&&!ln_n58_recovery_pins_protected(pins,ce,(uint32_t)u->block*128u)){
                candidate[ce]=unit;available++;break;
            }
            if(++unit==end)unit=first;
        }
        first=end;
    }
    if(available<3u)return false;
    unsigned chosen=0,omitted=(step+3u)&3u;
    for(unsigned ce=0;ce<4;ce++)if(candidate[ce]<s->policy.units&&(available==3u||ce!=omitted))
        lease->members[chosen++]=(uint16_t)candidate[ce];
    return chosen==3u;
}
static bool begin(struct ln_n58_wal_publish *p,const struct ln_n58_wal_scan *s,
    const struct ln_n58_wal_heads *h,const struct ln_n58_wal_data *d,struct ln_n58_wal_writer *io,
    uint8_t *snapshot,unsigned capacity,struct ln_n58_wal_publish_work *work,
    struct ln_n58_wal_merge_copy *merge,uint32_t now){
    bool merged=merge!=0;
    if(!span(p,sizeof(*p))||!span(s,sizeof(*s))||!span(d,sizeof(*d))||!span(io,sizeof(*io))||
       (((uintptr_t)p|(uintptr_t)s)&7u)||(((uintptr_t)d|(uintptr_t)io)&3u)||((uintptr_t)work&31u)||
       !capacity||capacity>LN_N58_WAL_SNAPSHOT_MAX||p->active||p->unsafe_latched||io->active!=merged||io->unsafe_latched||
       !io->frozen||!io->program||!io->idle||io->source!=d->source||!d->complete||d->active||d->error||d->unsafe_latched||
       !d->epoch||d->epoch==UINT32_MAX||d->epoch<=p->epoch||
       (merged?d->epoch!=io->consumed_epoch:d->epoch<=io->consumed_epoch)||
       d->source->epoch!=d->epoch||d->source->active!=merged||d->source->unsafe_latched||
       !s->complete||s->active||s->error||s->unsafe_latched||s->epoch!=d->epoch||
       s->next!=s->policy.units*128u||!s->result||s->result==LN_N58_WAL_SCAN_FAILED||
       !equal(&s->policy,d->base->policy,sizeof(s->policy)))return false;
    const void *mut[]={p,io,work,snapshot};const unsigned sizes[]={sizeof(*p),sizeof(*io),sizeof(*work),capacity};
    const void *in[]={s,d,d->base,d->base->wire,d->base->policy,d->base->work,d->pins,d->init,
        d->overlay.wire,d->entry,d->work,d->source};
    const unsigned n[]={sizeof(*s),sizeof(*d),sizeof(*d->base),d->base->bytes,sizeof(*d->base->policy),sizeof(*d->base->work),
        sizeof(*d->pins),4096,d->overlay.bytes,d->slots*sizeof(*d->entry),sizeof(*d->work),sizeof(*d->source)};
    for(unsigned a=0;a<4;a++){
        if(!span(mut[a],sizes[a]))return false;
        for(unsigned b=0;b<a;b++)if(!separate(mut[a],sizes[a],mut[b],sizes[b]))return false;
        for(unsigned b=0;b<12;b++)if(!separate(mut[a],sizes[a],in[b],n[b]))return false;
        if(h&&(!separate(mut[a],sizes[a],h,sizeof(*h))||!separate(mut[a],sizes[a],h->wire,4096)))return false;
        if(merged&&a!=1u&&(!separate(mut[a],sizes[a],merge,sizeof(*merge))||
            !separate(mut[a],sizes[a],merge->work,sizeof(*merge->work))||
            (!(a==3u&&snapshot==merge->proposal)&&
                !separate(mut[a],sizes[a],merge->proposal,merge->bytes))))return false;
    }
    uint64_t number;
    if(!ln_n58_wal_scan_next_lease(s,s->epoch,&number))return false;
    uint8_t old_lease[4096],sha[32];bool selected=s->result==LN_N58_WAL_SCAN_SELECTED;
    digest(d->base->wire,d->base->bytes,sha);if(!equal(sha,d->base_sha256,32))return false;
    digest(d->overlay.wire,d->overlay.bytes,sha);if(!equal(sha,d->overlay_sha256,32))return false;
    if(merged&&(!selected||s->selected.members!=7u||s->selected.pristine!=7u||
        !ln_n58_wal_unreadable_retired(&s->policy,&s->selected.lease,s->unreadable)||
        !h||h->damaged_mask||!ln_n58_wal_unreadable_retired(&s->policy,&s->selected.lease,h->unreadable)||
        (h->selected.generation&&(h->members!=7u||h->pristine!=7u))))return false;
    if(selected){
        if(!h||((uintptr_t)h&7u)||!h->complete||h->active||h->error||h->unsafe_latched||h->epoch!=s->epoch||h->next!=384u||
           !ln_n58_wal_scan_selected(s,s->epoch,old_lease)||!equal(old_lease,h->lease_wire,4096)||
           !equal(&h->policy,&s->policy,sizeof(h->policy))||!equal(&h->lease,&s->selected.lease,sizeof(h->lease))||
           !equal(h->lease_sha256,s->selected.sha256,32)||!equal(d->base_sha256,s->selected.lease.snapshot_sha256,32))return false;
        if(h->selected.generation){
            digest(h->wire,4096,sha);
            struct ln_n58_wal_head actual;
            if(!equal(sha,h->head_sha256,32)||!ln_n58_wal_head_decode(&s->policy,old_lease,h->wire,&actual)||
               actual.generation!=h->selected.generation||actual.body_bytes!=d->overlay.bytes||!equal(h->wire+256,d->overlay.wire,d->overlay.bytes))return false;
        }else if(d->overlay.bytes!=d->base->size[8]||!equal(d->overlay.wire,d->base->section[8],d->overlay.bytes))return false;
    }else{
        if(h||d->committed||(d->base->flags&LN_N58_WAL_BASELINE_CHANGED)||d->overlay.bytes!=d->base->size[8]||
           !equal(d->overlay.wire,d->base->section[8],d->overlay.bytes))return false;
        if(ln_read_le32(d->init+8)==2u&&!ln_n58_wal_baseline_original(d->base,d->init))return false;
    }
    uint32_t unreadable[3];for(unsigned j=0;j<3;j++)unreadable[j]=s->unreadable[j]|(h?h->unreadable[j]:0u);
    /* Recover the exact newest logical HEAD, then permanently exclude its
     * single corrected replica. A pristine previous lease and two pristine
     * HEAD copies are mandatory; this never relaxes the live write barrier.
     * The ordinary one-new-domain and seven-domain budgets still apply, and
     * all3 new BASE/lease copies must commit before reclamation can start. */
    if(selected&&h->selected.generation&&h->members==7u&&
       (h->pristine==3u||h->pristine==5u||h->pristine==6u)&&
       !h->damaged_mask&&s->selected.members==7u&&s->selected.pristine==7u){
        for(unsigned member=0;member<3u;member++)if(!(h->pristine&(1u<<member))){
            unsigned weak=s->selected.lease.members[member];
            unreadable[weak>>5]|=1u<<(weak&31u);
        }
    }
    if(!ln_n58_wal_unreadable_valid(&s->policy,selected?&s->selected.lease:0,unreadable))return false;
    struct ln_n58_wal_lease lease={.number=number};unsigned retired_count=0;
    if(selected)for(unsigned j=0;j<10;j++)lease.retired[j]=s->selected.lease.retired[j];
    for(unsigned unit=0;unit<s->policy.units;unit++){
        if(unreadable[unit>>5]&(1u<<(unit&31u)))lease.retired[unit>>3]|=(uint8_t)(1u<<(unit&7u));
        if(lease.retired[unit>>3]&(1u<<(unit&7u)))retired_count++;
    }
    if(s->policy.units-retired_count<7u||!choose_members(s,d->pins,&lease))return false;
    if(merged){
        if(merge->data!=d||merge->writer!=io||merge->bytes>capacity||
           !ln_n58_wal_merge_copy_poll(merge,now)||!ln_n58_wal_merge_copy_prepared(merge))return false;
        struct ln_n58_wal_baseline decoded;
        if(!ln_n58_wal_baseline_decode(&s->policy,d->init,d->pins,merge->proposal,merge->bytes,
            &work->baseline,&decoded)||!(decoded.flags&LN_N58_WAL_BASELINE_CHANGED)||
            decoded.sequence!=d->overlay.sequence+1u)return false;
        lease.snapshot_bytes=merge->bytes;
        if(snapshot!=merge->proposal)for(unsigned n=0;n<lease.snapshot_bytes;n++)snapshot[n]=merge->proposal[n];
    }else{
        if(!ln_n58_wal_data_allocator_state(d,work->frame,d->overlay.bytes))return false;
        lease.snapshot_bytes=ln_n58_wal_baseline_fold(d->base,d->pins,d->init,work->frame,d->overlay.bytes,&work->baseline,snapshot,capacity);
    }
    if(!lease.snapshot_bytes)return false;
    digest(snapshot,lease.snapshot_bytes,lease.snapshot_sha256);
    if(selected)for(unsigned j=0;j<32;j++)lease.parent_sha256[j]=s->selected.sha256[j];
    if(!ln_n58_wal_lease_encode(&s->policy,&lease,work->frame))return false;
    *p=(struct ln_n58_wal_publish){.policy=s->policy,.lease=lease,.data=d,.writer=io,.work=work,.snapshot=snapshot,
        .epoch=s->epoch,.parts=ln_n58_wal_snapshot_parts(lease.snapshot_bytes),.physical_bytes=ln_read_le32(d->base->wire+28),
        .active=true,.baseline_merged=merged};
    digest(work->frame,4096,p->lease_sha256);
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    if(!capture_publication(p))return fail(p,3);
#endif
    io->consumed_epoch=s->epoch;io->active=true;io->source->active=true;
    if(merged)merge->handed_off=true;
    return prepare(p);
}
bool ln_n58_wal_publish_begin(struct ln_n58_wal_publish *p,const struct ln_n58_wal_scan *s,
    const struct ln_n58_wal_heads *h,const struct ln_n58_wal_data *d,struct ln_n58_wal_writer *io,
    uint8_t *snapshot,unsigned capacity,struct ln_n58_wal_publish_work *work){
    return begin(p,s,h,d,io,snapshot,capacity,work,0,0);
}
bool ln_n58_wal_publish_merge_begin(struct ln_n58_wal_publish *p,const struct ln_n58_wal_scan *s,
    const struct ln_n58_wal_heads *h,struct ln_n58_wal_merge_copy *merge,
    uint8_t *snapshot,unsigned capacity,struct ln_n58_wal_publish_work *work,uint32_t now){
    if(!span(merge,sizeof(*merge))||((uintptr_t)merge&3u)||!ln_n58_wal_merge_copy_prepared(merge))return false;
    return begin(p,s,h,merge->data,merge->writer,snapshot,capacity,work,merge,now);
}
bool ln_n58_wal_publish_step(struct ln_n58_wal_publish *p,uint32_t epoch){
    if(!span(p,sizeof(*p))||((uintptr_t)p&7u)||!p->active||p->epoch!=epoch)return false;
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    if(!publication_current(p))return refuse_source(p);
    if((p->phase==LN_N58_WAL_PUBLISH_EMPTY||p->phase==LN_N58_WAL_PUBLISH_PROGRAM||p->phase==LN_N58_WAL_PUBLISH_VERIFY)&&
       !prepared_current(p))return refuse_source(p);
#endif
    if(!source_current(p))return fail(p,1);
    struct ln_n58_wal_writer *io=p->writer;
    if(p->phase==LN_N58_WAL_PUBLISH_BASE_IDLE||p->phase==LN_N58_WAL_PUBLISH_FINAL_IDLE){
        if(!observed(p,io->idle(io->source->context)))return false;
        if(!snapshot_current(p))return fail(p,3);
        if(p->phase==LN_N58_WAL_PUBLISH_BASE_IDLE){
            for(unsigned j=0;j<3;j++)if(p->verified_base[j]!=p->parts)return fail(p,4);
            p->lease_phase=true;p->member=p->index=0;return prepare(p);
        }
        if(p->verified_leases!=7u)return fail(p,4);
        p->phase=LN_N58_WAL_PUBLISH_DONE;p->active=false;p->complete=true;io->active=false;io->source->active=false;return true;
    }
    if(p->member>=3u)return fail(p,4);
    const struct ln_n58_wal_unit *unit=p->policy.unit+p->lease.members[p->member];
    uint32_t row=(uint32_t)unit->block*128u+(p->lease_phase?p->parts:p->index);
    if(p->phase==LN_N58_WAL_PUBLISH_EMPTY){
        if(!observed(p,io->source->read(io->source->context,unit->ce,row,p->work->readback,p->physical_bytes)))return false;
        if(!ln_n58_wal_media_erased(p->work->readback,p->physical_bytes))return fail(p,5);
        p->phase=LN_N58_WAL_PUBLISH_PROGRAM;return true;
    }
    if(p->phase==LN_N58_WAL_PUBLISH_PROGRAM){
#ifdef LN_N58_OS_PUBLICATION_SOURCE
        if(p->lease_phase?!snapshot_current(p):
           !fragment_current(p,p->snapshot+p->index*LN_N58_WAL_SNAPSHOT_DATA))return fail(p,3);
#else
        if(!snapshot_current(p))return fail(p,3);
#endif
        if(!ln_n58_wal_matches(p->work->encoded,p->physical_bytes,p->encoded_sha256))return fail(p,3);
        if(!observed(p,io->program(io->source->context,unit->ce,row,p->work->encoded,p->physical_bytes)))return false;
        p->phase=LN_N58_WAL_PUBLISH_VERIFY;return true;
    }
    if(p->phase==LN_N58_WAL_PUBLISH_VERIFY){
        if(!observed(p,io->source->read(io->source->context,unit->ce,row,p->work->readback,p->physical_bytes)))return false;
        if(!ln_n58_wal_matches(p->work->readback,p->physical_bytes,p->encoded_sha256))return fail(p,5);
        if(p->lease_phase){p->verified_leases|=1u<<p->member;p->member++;}
        else{
            p->verified_base[p->member]++;p->index++;
            if(p->index==p->parts){p->member++;p->index=0;}
        }
        if(p->member==3u){p->phase=p->lease_phase?LN_N58_WAL_PUBLISH_FINAL_IDLE:LN_N58_WAL_PUBLISH_BASE_IDLE;return true;}
        return prepare(p);
    }
    return fail(p,4);
}
