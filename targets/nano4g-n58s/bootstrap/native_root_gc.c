/* Linnet-owned native boot-tail collection proposals. No physical callbacks. */
#include "native_root_gc.h"
#include "journal_plan.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool inputs(const struct ln_n58_recovery_installation *i,const struct ln_n58_recovery_region *r,
    const struct ln_n58_recovery_scan *maps,const struct ln_n58_context_scan *context,
    struct ln_n58_root_gc_work *w,struct ln_n58_root_gc_proposal *out){
    if(!span(i,sizeof(*i))||!span(r,sizeof(*r))||!span(maps,sizeof(*maps))||!span(context,sizeof(*context))||
       ((uintptr_t)w&31u)||((uintptr_t)out&7u)||!separate(w,sizeof(*w),out,sizeof(*out)))return false;
    const void *v[]={i,r,maps,maps->table,context,context->table};
    const unsigned n[]={sizeof(*i),sizeof(*r),sizeof(*maps),maps->reference.bytes,sizeof(*context),4096};
    for(unsigned j=0;j<6;j++)if(!separate(w,sizeof(*w),v[j],n[j])||!separate(out,sizeof(*out),v[j],n[j]))return false;
    const struct ln_n58_recovery_root_scan *h=&r->scan;
    if(!r->complete||r->active||r->error||r->unsafe_latched||r->epoch!=h->epoch||r->next!=512u||
       r->prefix_good!=15u||r->prefix_bad||r->unreadable||r->primary_tail_bad||
       !h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       h->latest_mask!=7u||h->latest_pristine_mask!=7u||h->next!=3u*h->capacity||
       h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||h->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||
       !ln_n58_recovery_installation_matches(i,&h->latest)||
       !ln_n58_recovery_scan_matches(maps,h,&h->latest,7u)||
       !ln_n58_context_scan_matches(context,h,&h->latest,7u)||
       ln_read_le32(context->table+20)!=LN_N58_CONTEXT_INIT)return false;
    for(unsigned ce=0;ce<4;ce++)if(r->prefix_corrected[ce])return false;
    if(!ln_n58_recovery_root_encode(&h->latest,w->root,w->projection))return false;
    uint8_t sha[32];digest(w->root,4096,sha);return equal(sha,h->latest_digest,32);
}
static bool finish(const struct ln_n58_recovery_root_scan *h,struct ln_n58_recovery_root *next,
    bool close,const uint8_t semantic[32],struct ln_n58_root_gc_work *w,struct ln_n58_root_gc_proposal *out){
    static const uint8_t intent_domain[8]={'L','N','N','4','G','C','I','1'};
    static const uint8_t close_domain[8]={'L','N','N','4','G','C','C','1'};
    struct ln_sha256 hash;uint8_t claim[32];ln_sha256_init(&hash);
    ln_sha256_update(&hash,close?close_domain:intent_domain,8);
    ln_sha256_update(&hash,h->latest_digest,32);ln_sha256_finish(&hash,claim);
    next->state.generation++;
    for(unsigned n=0;n<32;n++){
        next->state.previous_sha256[n]=h->latest_digest[n];
        if(!close)next->state.operation_id[n]=claim[n];
    }
    if(!ln_n58_recovery_root_encode(next,w->root,w->projection)||!equal(semantic,w->root+820,32))return false;
    struct ln_n58_root_gc_proposal proposal={.generation=next->state.generation,.epoch=h->epoch,
        .victim=close?h->latest.state.victim:next->state.victim,.close=close,.complete=true};
    for(unsigned n=0;n<32;n++){
        proposal.parent_sha256[n]=h->latest_digest[n];proposal.claim[n]=claim[n];
    }
    digest(w->root,4096,proposal.sha256);*out=proposal;return true;
}
bool ln_n58_root_gc_intent(const struct ln_n58_recovery_installation *i,struct ln_n58_wal_mount *m,
    const struct ln_n58_recovery_region *r,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,struct ln_n58_root_gc_work *w,struct ln_n58_root_gc_proposal *out){
    if(!span(m,sizeof(*m))||!span(m->work,sizeof(*m->work))||!span(m->source,sizeof(*m->source))||
       !separate(w,sizeof(*w),m,sizeof(*m))||!separate(out,sizeof(*out),m,sizeof(*m))||
       !separate(w,sizeof(*w),m->work,sizeof(*m->work))||!separate(out,sizeof(*out),m->work,sizeof(*m->work))||
       !separate(w,sizeof(*w),m->source,sizeof(*m->source))||!separate(out,sizeof(*out),m->source,sizeof(*m->source))||
       !inputs(i,r,maps,context,w,out)||m->root!=&r->scan||m->map!=maps->table||m->init!=context->table||
       m->source->active||m->source->unsafe_latched||r->scan.latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       r->scan.latest.state.generation>=UINT64_MAX-9u||!ln_n58_wal_mount_active_root_repair(m,m->epoch))return false;
    struct ln_n58_journal_plan plan;
    if(!ln_n58_journal_plan_map(r->scan.capacity,r->scan.free_pages,r->scan.latest.state.generation,
        1u,r->scan.latest.map.fragments+3u,0,false,&plan))return false;
    uint8_t semantic[32];for(unsigned n=0;n<32;n++)semantic[n]=w->root[820+n];
    struct ln_n58_recovery_root next=r->scan.latest;
    next.state.phase=LN_N58_JOURNAL_ROOT_INTENT;next.state.victim=plan.victim[0];next.state.erase_incarnation=1;
    return finish(&r->scan,&next,false,semantic,w,out);
}
bool ln_n58_root_gc_close(const struct ln_n58_recovery_installation *i,const struct ln_n58_recovery_region *r,
    const struct ln_n58_recovery_scan *maps,const struct ln_n58_context_scan *context,
    const struct ln_n58_recovery_checkpoint *audit,struct ln_n58_root_gc_work *w,struct ln_n58_root_gc_proposal *out){
    if(!span(audit,sizeof(*audit))||!separate(w,sizeof(*w),audit,sizeof(*audit))||
       !separate(out,sizeof(*out),audit,sizeof(*audit))||!inputs(i,r,maps,context,w,out)||
       r->scan.latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT||r->scan.latest.state.generation>=UINT64_MAX-1u||
       !audit->complete||audit->active||audit->error||audit->unsafe_latched||!audit->epoch||
       audit->epoch>r->epoch||audit->victim!=r->scan.latest.state.victim||audit->capacity!=r->scan.capacity||
       audit->next!=audit->capacity||audit->table!=maps->table||audit->context!=context->table||
       !equal(audit->head_sha256,r->scan.latest_digest,32)||!audit->remaining_close_attempts||
       audit->high_water!=r->scan.high_water[audit->victim]||
       audit->checkpoint_page!=r->scan.latest_page[audit->victim])return false;
    uint8_t semantic[32];for(unsigned n=0;n<32;n++)semantic[n]=w->root[820+n];
    struct ln_n58_recovery_root next=r->scan.latest;
    next.state.phase=LN_N58_JOURNAL_ROOT_STABLE;next.state.victim=UINT32_MAX;next.state.erase_incarnation=0;
    return finish(&r->scan,&next,true,semantic,w,out);
}

static bool closed_disjoint(const struct ln_n58_closed_root_authority *a,const void *out,unsigned bytes) {
    return separate(out,bytes,a,sizeof(*a))&&separate(out,bytes,a->source,sizeof(*a->source))&&
        separate(out,bytes,a->installation,sizeof(*a->installation))&&
        separate(out,bytes,a->region,sizeof(*a->region));
}
bool ln_n58_closed_root_current(const struct ln_n58_closed_root_authority *a,unsigned members,
    unsigned prefixes,struct ln_n58_root_gc_work *w) {
    if(!span(a,sizeof(*a))||((uintptr_t)a&3u)||!span(a->source,sizeof(*a->source))||
       !span(a->installation,sizeof(*a->installation))||!span(a->region,sizeof(*a->region))||
       ((uintptr_t)a->region&7u)||((uintptr_t)a->source&3u)||((uintptr_t)a->installation&3u)||
       ((uintptr_t)w&31u)||!closed_disjoint(a,w,sizeof(*w))||
       !a->epoch||a->epoch==UINT32_MAX||a->source->epoch!=a->epoch||
       a->source->unsafe_latched||!a->source->read||!members||(members&~7u)||
       (prefixes&~15u)||!(prefixes&1u)||(prefixes&(members<<1))!=(members<<1))return false;
    const void *inputs[]={a,a->source,a->installation,a->region};
    const unsigned sizes[]={sizeof(*a),sizeof(*a->source),sizeof(*a->installation),sizeof(*a->region)};
    for(unsigned n=0;n<4;n++)for(unsigned j=0;j<n;j++)
        if(!separate(inputs[n],sizes[n],inputs[j],sizes[j]))return false;
    const struct ln_n58_recovery_region *r=a->region;const struct ln_n58_recovery_root_scan *h=&r->scan;
    if(!r->complete||r->active||r->error||r->unsafe_latched||r->epoch!=a->epoch||r->next!=512u||
       r->unreadable||r->primary_tail_bad||(r->prefix_good&prefixes)!=prefixes||(r->prefix_bad&prefixes)||
       !h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||h->epoch!=a->epoch||
       h->capacity<8u||h->capacity>126u||h->next!=3u*h->capacity||
       (h->latest_mask&~7u)||(h->latest_pristine_mask&~h->latest_mask)||
       (h->latest_pristine_mask&members)!=members||
       h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||h->latest.state.flags||
       h->latest.map_schema||h->latest.map.bytes||h->latest.map.fragments||
       !ln_n58_recovery_installation_matches(a->installation,&h->latest)||
       !ln_n58_recovery_root_same_membership(&h->membership,&h->latest)||
       !equal(a->root_sha256,h->latest_digest,32))return false;
    if(h->capacity!=128u-(h->latest.state.apple_bytes+1535u)/1536u)return false;
    for(unsigned m=0;m<3u;m++){
        if(h->high_water[m]>h->capacity||h->free_pages[m]!=h->capacity-h->high_water[m]||
           h->latest_page[m]>h->high_water[m]||!!h->latest_page[m]!=!!(h->latest_mask&(1u<<m)))return false;
    }
    for(unsigned role=0;role<4u;role++)if(prefixes&(1u<<role)){
        const uint8_t *expected=role?h->latest.state.apple_sha256:h->latest.state.bootstrap_sha256;
        if(r->prefix_corrected[role]||!equal(r->prefix_sha256[role],expected,32))return false;
    }
    if(!ln_n58_recovery_root_encode(&h->latest,w->root,w->projection))return false;
    uint8_t sha[32];digest(w->root,4096,sha);return equal(sha,a->root_sha256,32);
}
bool ln_n58_closed_root_bind(struct ln_n58_closed_root_authority *out,struct ln_n58_recovery_source *source,
    const struct ln_n58_recovery_installation *installation,const struct ln_n58_recovery_region *r,
    uint32_t epoch,struct ln_n58_root_gc_work *w) {
    if(!span(r,sizeof(*r))||((uintptr_t)r&7u)||!span(source,sizeof(*source))||((uintptr_t)source&3u)||
       source->active||!span(out,sizeof(*out))||((uintptr_t)out&3u))return false;
    struct ln_n58_closed_root_authority next={.source=source,.installation=installation,.region=r,.epoch=epoch};
    if(!closed_disjoint(&next,out,sizeof(*out))||!separate(out,sizeof(*out),w,sizeof(*w)))return false;
    const struct ln_n58_recovery_root_scan *h=&r->scan;
    unsigned members=h->latest_pristine_mask,prefixes=15u;
    if(h->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT){
        if(h->latest.state.victim>=3u)return false;
        unsigned peers=7u&~(1u<<h->latest.state.victim);
        members&=peers;prefixes=1u|(peers<<1);
    }
    for(unsigned n=0;n<32u;n++)next.root_sha256[n]=h->latest_digest[n];
    if(!ln_n58_closed_root_current(&next,members,prefixes,w))return false;
    *out=next;return true;
}
bool ln_n58_closed_root_gc_intent(const struct ln_n58_closed_root_authority *a,struct ln_n58_root_gc_work *w,
    struct ln_n58_root_gc_proposal *out) {
    if(!ln_n58_closed_root_current(a,7u,15u,w)||!closed_disjoint(a,out,sizeof(*out))||
       !separate(w,sizeof(*w),out,sizeof(*out))||((uintptr_t)out&7u))return false;
    const struct ln_n58_recovery_root_scan *h=&a->region->scan;
    if(!ln_n58_recovery_root_scan_closed(h,a->epoch)||h->latest.state.generation>=UINT64_MAX-9u)return false;
    struct ln_n58_journal_plan plan;
    if(!ln_n58_journal_plan_map(h->capacity,h->free_pages,h->latest.state.generation,1u,0,0,false,&plan))return false;
    uint8_t semantic[32];for(unsigned n=0;n<32;n++)semantic[n]=w->root[820+n];
    struct ln_n58_recovery_root next=h->latest;
    next.state.phase=LN_N58_JOURNAL_ROOT_INTENT;next.state.victim=plan.victim[0];next.state.erase_incarnation=1;
    return finish(h,&next,false,semantic,w,out);
}
bool ln_n58_closed_root_gc_close(const struct ln_n58_closed_root_authority *a,
    const struct ln_n58_recovery_checkpoint *audit,struct ln_n58_root_gc_work *w,
    struct ln_n58_root_gc_proposal *out) {
    if(!ln_n58_closed_root_current(a,7u,15u,w)||!closed_disjoint(a,out,sizeof(*out))||
       !closed_disjoint(a,audit,sizeof(*audit))||((uintptr_t)audit&3u)||((uintptr_t)out&7u)||
       !separate(out,sizeof(*out),audit,sizeof(*audit))||!separate(w,sizeof(*w),audit,sizeof(*audit))||
       !separate(w,sizeof(*w),out,sizeof(*out)))return false;
    const struct ln_n58_recovery_root_scan *h=&a->region->scan;
    unsigned v=h->latest.state.victim;
    if(h->latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT||v>=3u||h->latest.state.generation>=UINT64_MAX-1u||
       !audit->complete||audit->active||audit->error||audit->unsafe_latched||!audit->epoch||audit->epoch>a->epoch||
       audit->victim!=v||audit->capacity!=h->capacity||audit->next!=h->capacity||audit->table||audit->context||
       audit->reference.bytes||audit->reference.fragments||audit->fragments||audit->pristine||
       audit->record_attempts!=2u||audit->attempt_limit!=2u||!audit->checkpoint_page||audit->checkpoint_page>2u||
       audit->checkpoint_page!=h->latest_page[v]||audit->high_water!=h->high_water[v]||
       audit->high_water<audit->checkpoint_page||audit->high_water-audit->checkpoint_page>=2u||
       audit->remaining_close_attempts!=2u-(audit->high_water-audit->checkpoint_page)||
       !equal(audit->head_sha256,a->root_sha256,32))return false;
    uint8_t semantic[32];for(unsigned n=0;n<32;n++)semantic[n]=w->root[820+n];
    struct ln_n58_recovery_root next=h->latest;
    next.state.phase=LN_N58_JOURNAL_ROOT_STABLE;next.state.victim=UINT32_MAX;next.state.erase_incarnation=0;
    return finish(h,&next,true,semantic,w,out);
}
/* Each frame must also have been read pristine at its exact named member in the current
 * exclusive region scan. A RAM caller can fabricate CPU bytes. Fold location/status into
 * the independently owned scanner, not an endpoint argument or retained host receipt. */
bool ln_n58_closed_root_gc_lineage(const struct ln_n58_closed_root_authority *a,const uint8_t *first,unsigned m0,
    const uint8_t *second,unsigned m1,struct ln_n58_root_gc_work *w) {
    if(!span(a,sizeof(*a))||!span(a->region,sizeof(*a->region))||m0>=3u||m1>=3u||m0==m1||
       !separate(first,1536,second,1536)||!closed_disjoint(a,first,1536)||!closed_disjoint(a,second,1536)||
       !separate(first,1536,w,sizeof(*w))||!separate(second,1536,w,sizeof(*w)))return false;
    const struct ln_n58_recovery_root_scan *h=&a->region->scan;
    if(!ln_n58_closed_root_current(a,h->latest_pristine_mask,15u,w)||
       h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||h->latest.state.generation<3u)return false;
    const uint8_t *frames[2]={first,second};unsigned members[2]={m0,m1};
    struct ln_n58_recovery_root parent;
    for(unsigned n=0;n<2u;n++){
        if(!ln_n58_recovery_root_frame_record(frames[n],members[n],&parent,w->projection)||
           !equal(frames[n]+32,h->latest.state.previous_sha256,32))return false;
    }
    unsigned victim=parent.state.victim;
    if(parent.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||parent.state.flags||
       parent.state.phase!=LN_N58_JOURNAL_ROOT_INTENT||victim>=3u||victim==m0||victim==m1||
       parent.state.generation!=h->latest.state.generation-1u)return false;
    parent.state.generation++;parent.state.phase=LN_N58_JOURNAL_ROOT_STABLE;
    parent.state.victim=UINT32_MAX;parent.state.erase_incarnation=0;
    for(unsigned n=0;n<32u;n++)parent.state.previous_sha256[n]=h->latest.state.previous_sha256[n];
    if(!ln_n58_recovery_root_encode(&parent,w->root,w->projection))return false;
    uint8_t sha[32];digest(w->root,4096,sha);return equal(sha,a->root_sha256,32);
}
