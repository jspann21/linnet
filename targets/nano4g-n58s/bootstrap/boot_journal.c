/* Linnet-owned root binding; attempt/rollback semantics live in linnet_boot.c. */
#include "boot_change_internal.h"
#include "native_boot_handoff.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned bytes){return p&&(uintptr_t)p<=UINTPTR_MAX-bytes;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static bool identity(const uint8_t p[32]){
    unsigned any=0,different=0;for(unsigned n=0;n<32;n++){any|=p[n];different|=p[n]^255u;}
    return any&&different;
}
static void hash(const uint8_t *p,unsigned bytes,uint8_t digest[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,digest);
}
enum ln_n58_boot_change_result ln_n58_boot_change_prepare(const uint8_t *source,
    const struct ln_n58_boot_change *q,const uint8_t *image,unsigned bytes,
    struct ln_n58_boot_change_work *w,uint8_t *out){
    if(!separate(source,4096,q,sizeof(*q))||!separate(source,4096,w,sizeof(*w))||
       !separate(source,4096,out,4096)||!separate(q,sizeof(*q),w,sizeof(*w))||
       !separate(q,sizeof(*q),out,4096)||!separate(w,sizeof(*w),out,4096)||
       ((uintptr_t)q&3u)||((uintptr_t)w&7u)||!ln_n58_boot_request_valid(q,image,bytes))
        return LN_N58_BOOT_CHANGE_REFUSED;
    bool needs_image=q->kind==LN_N58_BOOT_OFFER||q->kind==LN_N58_BOOT_ATTEMPT;
    if(needs_image&&(!separate(image,bytes,source,4096)||!separate(image,bytes,w,sizeof(*w))||
       !separate(image,bytes,out,4096)))return LN_N58_BOOT_CHANGE_REFUSED;
    uint8_t digest[32];hash(source,4096,digest);
    if(!equal(digest,q->expected_root_sha256,32)||!ln_n58_journal_root_decode(source,&w->root)||
       w->root.phase!=LN_N58_JOURNAL_ROOT_STABLE||equal(q->operation_id,w->root.semantic_id,32)||
       equal(q->operation_id,w->root.operation_id,32))return LN_N58_BOOT_CHANGE_REFUSED;
    struct ln_n58_journal_root *r=&w->root;
    enum ln_n58_boot_change_result applied=ln_n58_boot_change_apply(r,q,image,bytes);
    if(applied!=LN_N58_BOOT_CHANGE_PREPARED)return applied;
    if(r->generation>=UINT64_MAX-1u)return LN_N58_BOOT_CHANGE_REFUSED;
    r->generation++;
    for(unsigned n=0;n<32;n++){
        r->previous_sha256[n]=q->expected_root_sha256[n];
        r->operation_id[n]=r->semantic_id[n]=q->operation_id[n];
    }
    return ln_n58_journal_root_encode(r,out)?LN_N58_BOOT_CHANGE_PREPARED:LN_N58_BOOT_CHANGE_REFUSED;
}


bool ln_n58_boot_request_valid(const struct ln_n58_boot_change *q,const uint8_t *image,unsigned bytes){
    if(!span(q,sizeof(*q))||((uintptr_t)q&3u)||!identity(q->operation_id)||
       q->kind<LN_N58_BOOT_OFFER||q->kind>LN_N58_BOOT_HEALTHY)return false;
    bool needs_image=q->kind==LN_N58_BOOT_OFFER||q->kind==LN_N58_BOOT_ATTEMPT;
    if(needs_image){
        if(bytes<LINNET_IMAGE_HEADER_SIZE+4u||bytes>0x00400000u||q->slot>1u||q->readiness||
           !separate(image,bytes,q,sizeof(*q)))return false;
    }else if(image||bytes||q->valid_slots||
        (q->kind==LN_N58_BOOT_RESET?(q->slot!=LINNET_BOOT_NO_SLOT||q->readiness):
          (q->slot>1u||(q->readiness&~LINNET_BOOT_HEALTH_ALL))))return false;
    return !((q->kind==LN_N58_BOOT_OFFER&&q->valid_slots)||
       (q->kind==LN_N58_BOOT_ATTEMPT&&(!q->valid_slots||(q->valid_slots&~3u))));
}
enum ln_n58_boot_change_result ln_n58_boot_change_apply_progress(struct ln_n58_journal_root *r,
    const struct ln_n58_boot_change *q,const uint8_t *image,unsigned bytes,
    void (*progress)(void *),void *context){
    if(!span(r,sizeof(*r))||((uintptr_t)r&7u)||!ln_n58_boot_request_valid(q,image,bytes)||
       !separate(r,sizeof(*r),q,sizeof(*q))||r->phase!=LN_N58_JOURNAL_ROOT_STABLE||
       equal(q->operation_id,r->semantic_id,32)||equal(q->operation_id,r->operation_id,32))
        return LN_N58_BOOT_CHANGE_REFUSED;
    bool needs_image=q->kind==LN_N58_BOOT_OFFER||q->kind==LN_N58_BOOT_ATTEMPT;
    if(needs_image&&!separate(r,sizeof(*r),image,bytes))return LN_N58_BOOT_CHANGE_REFUSED;
    uint8_t digest[32];
    struct ln_image_info image_info;
    if(needs_image){
        const struct ln_image_policy policy={.target=1285,.allowed_profiles=LN_N58_NATIVE_OS_PROFILES,
            .ram_start=0x08000000,.ram_size=0x00400000-LINNET_IMAGE_HEADER_SIZE};
        if(ln_image_validate_progress(image,bytes,&policy,&image_info,progress,context)!=LINNET_IMAGE_OK)return LN_N58_BOOT_CHANGE_REFUSED;
        struct ln_sha256 h;ln_sha256_init(&h);
        ln_sha256_update_progress(&h,image,bytes,progress,context);ln_sha256_finish(&h,digest);
        if(q->kind==LN_N58_BOOT_ATTEMPT&&
           (ln_boot_select(&r->boot,(uint8_t)q->valid_slots)!=q->slot||
            r->slot_bytes[q->slot]!=bytes||!equal(r->slot_build[q->slot],image_info.build_id,32)||
            !equal(r->slot_sha256[q->slot],digest,32)))return LN_N58_BOOT_CHANGE_REFUSED;
    }
    uint8_t before[LINNET_BOOT_STATE_SIZE],after[LINNET_BOOT_STATE_SIZE];
    if(!ln_boot_state_encode(&r->boot,before,sizeof before))return LN_N58_BOOT_CHANGE_REFUSED;
    int result=0;
    switch(q->kind){
    case LN_N58_BOOT_OFFER:
        result=ln_boot_offer_candidate(&r->boot,(uint8_t)q->slot);
        if(result){
            r->slot_bytes[q->slot]=bytes;
            for(unsigned n=0;n<32;n++){r->slot_build[q->slot][n]=image_info.build_id[n];r->slot_sha256[q->slot][n]=digest[n];}
        }
        break;
    case LN_N58_BOOT_ATTEMPT:result=ln_boot_begin_attempt(&r->boot,(uint8_t)q->slot);break;
    case LN_N58_BOOT_RESET:result=ln_boot_after_reset(&r->boot);break;
    case LN_N58_BOOT_HEALTHY:result=ln_boot_mark_healthy(&r->boot,(uint8_t)q->slot,q->readiness);break;
    default:break;
    }
    if(!result||!ln_boot_state_encode(&r->boot,after,sizeof after))return LN_N58_BOOT_CHANGE_REFUSED;
    if(equal(before,after,sizeof before))return LN_N58_BOOT_CHANGE_UNCHANGED;
    return LN_N58_BOOT_CHANGE_PREPARED;
}
enum ln_n58_boot_change_result ln_n58_boot_change_apply(struct ln_n58_journal_root *r,
    const struct ln_n58_boot_change *q,const uint8_t *image,unsigned bytes){
    return ln_n58_boot_change_apply_progress(r,q,image,bytes,0,0);
}
