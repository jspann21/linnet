#include "recovery_drain_plan.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool all(const uint8_t *p,unsigned n,unsigned value){
    for(unsigned j=0;j<n;j++)if(p[j]!=value)return false;return true;
}
static bool hash_matches(const uint8_t *p,unsigned n,const uint8_t *expected){
    struct ln_sha256 h;uint8_t digest[32];
    ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,digest);
    return equal(digest,expected,32);
}
static bool fail(struct ln_n58_drain_plan_work *w,unsigned error){w->error=error;return false;}
bool ln_n58_drain_plan_decode(const struct ln_n58_drain_reference *r,
    const uint8_t *wire,uint8_t *expanded,unsigned capacity,
    struct ln_n58_drain_plan_work *w,struct ln_n58_drain_plan_view *out){
    if(!ln_n58_drain_reference_valid(r)||((uintptr_t)w&7u)||((uintptr_t)out&3u)||
       !capacity||capacity>LN_N58_PLAN_EXPANDED_MAX)return false;
    const void *p[]={r,wire,expanded,w,out};
    const unsigned size[]={sizeof(*r),r->bytes,capacity,sizeof(*w),sizeof(*out)};
    for(unsigned n=0;n<5;n++){
        if(!span(p[n],size[n]))return false;
        for(unsigned j=0;j<n;j++)if(!separate(p[n],size[n],p[j],size[j]))return false;
    }
    uint8_t *zero=(uint8_t *)w;for(unsigned n=0;n<sizeof(*w);n++)zero[n]=0;
    w->reference=*r;
    static const uint8_t magic[]={'L','N','N','4','D','R','P','1'};
    unsigned raw_bytes=ln_read_le32(wire+20),stored=ln_read_le32(wire+24),
        base_bytes=ln_read_le32(wire+28),map_bytes=ln_read_le32(wire+32);
    if(!equal(wire,magic,8)||ln_read_le32(wire+8)!=1u||ln_read_le32(wire+12)!=512u||
       ln_read_le32(wire+16)!=r->bytes||stored!=r->bytes-516u||
       ln_read_le32(wire+36)!=1u||ln_read_le32(wire+40)||
       base_bytes<516u||base_bytes>LN_N58_WAL_SNAPSHOT_MAX||
       map_bytes<144u||map_bytes>LN_N58_RECOVERY_MAP_MAX||(map_bytes-132u)%12u||
       raw_bytes!=12288u+map_bytes+base_bytes||raw_bytes>capacity||
       !equal(wire+64,r->installation_id,32)||!equal(wire+96,r->mount_nonce,32)||
       !all(wire+376,132,255)||ln_read_le32(wire+508)!=ln_crc32(wire,508)||
       ln_read_le32(wire+r->bytes-4u)!=ln_crc32(wire,r->bytes-4u))return fail(w,LN_N58_DRAIN_HEADER);
    if(!hash_matches(wire,r->bytes,r->sha256)||!hash_matches(wire+512,stored,wire+320))
        return fail(w,LN_N58_DRAIN_HASH);
    if(!ln_n58_recovery_plan_unpack(wire+512,stored,expanded,raw_bytes))return fail(w,LN_N58_DRAIN_STREAM);
    const uint8_t *init=expanded+4096,*map=expanded+8192,
        *lease=map+map_bytes,*base=lease+4096;
    if(!hash_matches(expanded,4096,wire+128)||!hash_matches(init,4096,wire+160)||
       !hash_matches(base,base_bytes,wire+192)||!hash_matches(map,map_bytes,wire+224)||
       !hash_matches(lease,4096,wire+256))return fail(w,LN_N58_DRAIN_HASH);
    if(!ln_n58_recovery_root_decode(expanded,&w->root,w->projection))return fail(w,LN_N58_DRAIN_ROOT);
    const struct ln_n58_recovery_root *root=&w->root;
    if(root->native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
       root->state.flags!=LN_N58_JOURNAL_ROOT_OPEN||root->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       root->state.boot.attempt_pending||root->state.boot.candidate_slot!=255u||
       root->state.boot.confirmed_slot>=2u||root->state.generation!=ln_read_le64(wire+44)||
       root->state.boot.generation!=ln_read_le32(wire+52)||
       root->state.physical_blocks!=ln_read_le32(wire+56)||
       root->state.physical_bytes!=ln_read_le32(wire+60)||
       root->state.usable!=ln_read_le32(wire+360)||
       root->state.media_first_page!=ln_read_le32(wire+364)||
       root->state.media_pages!=ln_read_le32(wire+368)||
       !equal(root->state.installation_id,r->installation_id,32)||
       !equal(root->state.mount_nonce,r->mount_nonce,32)||
       !equal(root->state.context_sha256,wire+160,32)||
       !equal(root->map.sha256,wire+224,32)||root->map.bytes!=map_bytes||
       !equal(root->recovery_sha256,wire+288,32))return fail(w,LN_N58_DRAIN_ROOT);
    if(!ln_n58_context_policy_from_root(root,&w->context)||ln_read_le32(init+20)!=LN_N58_CONTEXT_INIT||
       !ln_n58_wal_policy_build(&w->context,init,root->state.context_sha256,&w->policy))
        return fail(w,LN_N58_DRAIN_INIT);
    if(!ln_n58_recovery_pins_build(&w->pins,&w->context.recovery,&root->map,map,map_bytes))
        return fail(w,LN_N58_DRAIN_MAP);
    if(!ln_n58_wal_lease_decode(&w->policy,lease,&w->lease)||
       w->lease.number!=ln_read_le64(wire+352)||w->lease.snapshot_bytes!=base_bytes||
       !equal(w->lease.snapshot_sha256,wire+192,32))return fail(w,LN_N58_DRAIN_LEASE);
    if(!ln_n58_wal_baseline_decode(&w->policy,init,&w->pins,base,base_bytes,&w->baseline_work,&w->baseline)||
       !(w->baseline.flags&LN_N58_WAL_BASELINE_REFERENCES)||
       w->baseline.sequence!=ln_read_le32(wire+372))return fail(w,LN_N58_DRAIN_BASE);
    if(w->baseline.logs||w->baseline.free_count!=20u)return fail(w,LN_N58_DRAIN_UNFLUSHED);
    for(unsigned n=0;n<w->baseline.overlay.units;n++){
        struct ln_n58_wal_data_unit unit;
        if(!ln_n58_wal_state_unit(&w->baseline.overlay,n,&unit)||!all(unit.committed,16,0))
            return fail(w,LN_N58_DRAIN_UNFLUSHED);
    }
    w->seal=ln_crc32((const uint8_t *)w,offsetof(struct ln_n58_drain_plan_work,seal));
    *out=(struct ln_n58_drain_plan_view){.root=expanded,.init=init,.map=map,.lease=lease,.base=base,
        .work=w,.expanded_bytes=raw_bytes,.map_bytes=map_bytes,.base_bytes=base_bytes};return true;
}
bool ln_n58_drain_plan_matches(const struct ln_n58_drain_plan_view *v,
    const struct ln_n58_recovery_root *r,const uint8_t *context){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->work,sizeof(*v->work))||
       ((uintptr_t)v->work&7u)||v->work->error||
       v->work->seal!=ln_crc32((const uint8_t *)v->work,offsetof(struct ln_n58_drain_plan_work,seal))||
       !ln_n58_drain_reference_valid(&v->work->reference)||
       v->expanded_bytes!=12288u+v->map_bytes+v->base_bytes||
       v->map_bytes<144u||v->map_bytes>LN_N58_RECOVERY_MAP_MAX||
       v->base_bytes<516u||v->base_bytes>LN_N58_WAL_SNAPSHOT_MAX||
       !span(v->root,v->expanded_bytes)||v->init!=v->root+4096u||
       v->map!=v->root+8192u||v->lease!=v->map+v->map_bytes||v->base!=v->lease+4096u||
       !separate(v,sizeof(*v),r,sizeof(*r))||!separate(v,sizeof(*v),context,4096)||
       !separate(v->work,sizeof(*v->work),r,sizeof(*r))||
       !separate(v->work,sizeof(*v->work),context,4096)||
       !separate(v->root,v->expanded_bytes,r,sizeof(*r))||
       !separate(v->root,v->expanded_bytes,context,4096)||
       !separate(r,sizeof(*r),context,4096))return false;
    const struct ln_n58_recovery_root *source=&v->work->root;
    if(!ln_n58_recovery_root_same_membership(source,r)||
       r->native_ownership!=LN_N58_RECOVERY_NATIVE_DRAIN||
       r->state.flags!=LN_N58_JOURNAL_ROOT_OPEN||r->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       source->state.generation>=UINT64_MAX-1u||r->state.generation!=source->state.generation+1u||
       !hash_matches(v->root,4096,r->state.previous_sha256)||
       !equal(v->work->reference.installation_id,r->state.installation_id,32)||
       !equal(v->work->reference.mount_nonce,r->state.mount_nonce,32)||
       !equal(source->state.mount_nonce,r->state.mount_nonce,32)||
       !equal(&source->map,&r->map,sizeof(source->map)))return false;
    uint8_t boot[LINNET_BOOT_STATE_SIZE];struct ln_n58_context_policy policy;
    if(!ln_boot_state_encode(&r->state.boot,boot,sizeof(boot))||!equal(boot,v->root+136,sizeof(boot))||
       !equal(source->state.slot_bytes,r->state.slot_bytes,sizeof(source->state.slot_bytes))||
       !equal(source->state.slot_build,r->state.slot_build,sizeof(source->state.slot_build))||
       !equal(source->state.slot_sha256,r->state.slot_sha256,sizeof(source->state.slot_sha256))||
       !ln_n58_context_policy_from_root(r,&policy)||
       !ln_n58_context_validate(&policy,context,r->state.context_sha256)||
       ln_read_le32(context+20)!=LN_N58_CONTEXT_DRAIN||
       !equal(context+464,v->work->reference.sha256,32)||
       r->state.control_usn!=ln_read_le32(context+52)||
       r->state.data_sequence!=ln_read_le32(context+56)||
       !equal(r->state.controls,context+64,6)||
       !equal(r->state.vfl_sha256,context+208,128)||
       !equal(r->state.factory_sha256,context+336,128))return false;
    return true;
}
