/* DRAIN lineage codecs only. No I/O or ordinary startup integration. */
#include "recovery_drain_root.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool matches(const uint8_t *p,unsigned n,const uint8_t expected[32]){
    uint8_t sha[32];digest(p,n,sha);return equal(sha,expected,32);
}
static bool inputs(const struct ln_n58_drain_plan_view *v,const uint8_t *context,
    struct ln_n58_drain_root_work *w){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->work,sizeof(*v->work))||
       ((uintptr_t)v->work&7u)||v->work->error||
       v->work->seal!=ln_crc32((const uint8_t *)v->work,offsetof(struct ln_n58_drain_plan_work,seal))||
       !span(w,sizeof(*w))||((uintptr_t)w&7u)||!span(context,4096)||
       v->map_bytes<144u||v->map_bytes>LN_N58_RECOVERY_MAP_MAX||
       v->base_bytes<516u||v->base_bytes>LN_N58_WAL_SNAPSHOT_MAX||
       v->expanded_bytes!=12288u+v->map_bytes+v->base_bytes||
       !span(v->root,v->expanded_bytes)||v->init!=v->root+4096u||v->map!=v->root+8192u||
       v->lease!=v->map+v->map_bytes||v->base!=v->lease+4096u)return false;
    const void *p[]={v,v->work,v->root,context};
    const unsigned n[]={sizeof(*v),sizeof(*v->work),v->expanded_bytes,4096};
    for(unsigned i=0;i<4u;i++)if(!separate(w,sizeof(*w),p[i],n[i]))return false;
    return separate(context,4096,v,sizeof(*v))&&separate(context,4096,v->work,sizeof(*v->work))&&
        separate(context,4096,v->root,v->expanded_bytes);
}
static bool make_genesis(const struct ln_n58_drain_plan_view *v,const uint8_t *context,
    struct ln_n58_drain_root_work *w){
    const struct ln_n58_drain_plan_work *plan=v->work;
    /* The seal protects decoded fields, not their external source buffers.
     * Recheck every external byte before it can influence the new identity. */
    if(!ln_n58_recovery_root_encode(&plan->root,w->normalized_wire,w->projection)||
       !equal(w->normalized_wire,v->root,4096)||
       !matches(v->init,4096,plan->root.state.context_sha256)||
       !matches(v->map,v->map_bytes,plan->root.map.sha256)||
       !matches(v->base,v->base_bytes,plan->lease.snapshot_sha256)||
       !ln_n58_wal_lease_encode(&plan->policy,&plan->lease,w->normalized_wire)||
       !equal(w->normalized_wire,v->lease,4096))return false;
    w->genesis=plan->root;
    struct ln_n58_journal_root *r=&w->genesis.state;
    if(r->generation>=UINT64_MAX-1u)return false;
    r->generation++;r->phase=LN_N58_JOURNAL_ROOT_STABLE;
    r->victim=UINT32_MAX;r->erase_incarnation=0;
    w->genesis.native_ownership=LN_N58_RECOVERY_NATIVE_DRAIN;
    digest(v->root,4096,r->previous_sha256);digest(context,4096,r->context_sha256);
    r->control_usn=ln_read_le32(context+52);r->data_sequence=ln_read_le32(context+56);
    for(unsigned n=0;n<3u;n++)r->controls[n]=(uint16_t)(context[64+2*n]|context[65+2*n]<<8);
    for(unsigned n=0;n<128u;n++){
        ((uint8_t *)r->vfl_sha256)[n]=context[208+n];
        ((uint8_t *)r->factory_sha256)[n]=context[336+n];
    }
    static const uint8_t domain[8]={'L','N','N','4','D','I','D','1'};
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);
    ln_sha256_update(&h,r->installation_id,32);ln_sha256_update(&h,r->mount_nonce,32);
    ln_sha256_update(&h,r->previous_sha256,32);ln_sha256_update(&h,plan->reference.sha256,32);
    ln_sha256_update(&h,r->context_sha256,32);ln_sha256_finish(&h,r->semantic_id);
    for(unsigned n=0;n<32u;n++)r->operation_id[n]=r->semantic_id[n];
    return ln_n58_drain_plan_matches(v,&w->genesis,context)&&
        ln_n58_recovery_root_encode(&w->genesis,w->genesis_wire,w->projection);
}
bool ln_n58_drain_root_genesis(const struct ln_n58_drain_plan_view *v,
    const uint8_t *context,struct ln_n58_drain_root_work *w,uint8_t *out){
    if(!inputs(v,context,w)||!separate(out,4096,w,sizeof(*w))||
       !separate(out,4096,v,sizeof(*v))||!separate(out,4096,v->work,sizeof(*v->work))||
       !separate(out,4096,v->root,v->expanded_bytes)||!separate(out,4096,context,4096)||
       !make_genesis(v,context,w))return false;
    for(unsigned n=0;n<4096u;n++)out[n]=w->genesis_wire[n];return true;
}
static bool family(struct ln_n58_drain_root_work *w,const struct ln_n58_recovery_root *r,
    const uint8_t *wire){
    if(r->state.generation<w->genesis.state.generation||
       ((r->state.generation-w->genesis.state.generation)&1u)!=r->state.phase||
       (r->state.phase==LN_N58_JOURNAL_ROOT_INTENT&&r->state.erase_incarnation!=1u))return false;
    w->normalized=w->genesis;
    w->normalized.state.generation=r->state.generation;
    w->normalized.state.phase=r->state.phase;w->normalized.state.victim=r->state.victim;
    w->normalized.state.erase_incarnation=r->state.erase_incarnation;
    for(unsigned n=0;n<32u;n++){
        w->normalized.state.previous_sha256[n]=r->state.previous_sha256[n];
        w->normalized.state.operation_id[n]=r->state.operation_id[n];
    }
    return ln_n58_recovery_root_encode(&w->normalized,w->normalized_wire,w->projection)&&
        equal(w->normalized_wire,wire,4096);
}
bool ln_n58_drain_root_gc_edge(const struct ln_n58_drain_plan_view *v,
    const uint8_t *context,const uint8_t *genesis,const uint8_t *parent,const uint8_t *child,
    struct ln_n58_drain_root_work *w){
    if(!inputs(v,context,w))return false;
    const uint8_t *p[]={genesis,parent,child};
    for(unsigned i=0;i<3u;i++){
        if(!separate(p[i],4096,w,sizeof(*w))||!separate(p[i],4096,v,sizeof(*v))||
           !separate(p[i],4096,v->work,sizeof(*v->work))||
           !separate(p[i],4096,v->root,v->expanded_bytes)||!separate(p[i],4096,context,4096))return false;
        for(unsigned j=0;j<i;j++)if(!separate(p[i],4096,p[j],4096))return false;
    }
    if(!make_genesis(v,context,w)||!equal(genesis,w->genesis_wire,4096)||
       !ln_n58_recovery_root_decode(parent,&w->parent,w->projection)||
       !ln_n58_recovery_root_decode(child,&w->child,w->projection)||
       !family(w,&w->parent,parent)||!family(w,&w->child,child)||
       w->parent.state.generation>=UINT64_MAX-1u||
       w->child.state.generation!=w->parent.state.generation+1u||
       !matches(parent,4096,w->child.state.previous_sha256))return false;
    if(w->parent.state.generation==w->genesis.state.generation&&!equal(parent,genesis,4096))return false;
    if(w->parent.state.phase==LN_N58_JOURNAL_ROOT_INTENT){
        return w->child.state.phase==LN_N58_JOURNAL_ROOT_STABLE&&
            equal(w->parent.state.operation_id,w->child.state.operation_id,32);
    }
    if(w->child.state.phase!=LN_N58_JOURNAL_ROOT_INTENT||w->child.state.victim>=3u)return false;
    static const uint8_t domain[8]={'L','N','N','4','D','G','I','1'};
    uint8_t parent_sha[32],genesis_sha[32],claim[32],edge[12];
    digest(parent,4096,parent_sha);digest(genesis,4096,genesis_sha);
    ln_write_le32(edge,w->child.state.victim);ln_write_le64(edge+4,w->child.state.generation);
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);
    ln_sha256_update(&h,w->genesis.state.semantic_id,32);ln_sha256_update(&h,genesis_sha,32);
    ln_sha256_update(&h,parent_sha,32);ln_sha256_update(&h,edge,12);ln_sha256_finish(&h,claim);
    return equal(claim,w->child.state.operation_id,32);
}
