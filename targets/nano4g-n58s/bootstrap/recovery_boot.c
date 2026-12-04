#include "recovery_boot.h"
#include "boot_change_internal.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b){for(unsigned n=0;n<32;n++)if(a[n]!=b[n])return false;return true;}
enum ln_n58_boot_change_result ln_n58_recovery_boot_prepare_progress(const uint8_t *source,
    const struct ln_n58_boot_change *q,const uint8_t *image,unsigned bytes,
    struct ln_n58_recovery_boot_work *w,uint8_t *out,void (*progress)(void *),void *context){
    if(!separate(source,4096,q,sizeof(*q))||!separate(source,4096,w,sizeof(*w))||
       !separate(source,4096,out,4096)||!separate(q,sizeof(*q),w,sizeof(*w))||
       !separate(q,sizeof(*q),out,4096)||!separate(w,sizeof(*w),out,4096)||
       ((uintptr_t)q&3u)||((uintptr_t)w&7u)||!ln_n58_boot_request_valid(q,image,bytes))
        return LN_N58_BOOT_CHANGE_REFUSED;
    bool needs_image=q->kind==LN_N58_BOOT_OFFER||q->kind==LN_N58_BOOT_ATTEMPT;
    if(needs_image&&(!separate(image,bytes,source,4096)||!separate(image,bytes,w,sizeof(*w))||
       !separate(image,bytes,out,4096)))return LN_N58_BOOT_CHANGE_REFUSED;
    uint8_t digest[32];struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,source,4096);ln_sha256_finish(&h,digest);
    if(!equal(digest,q->expected_root_sha256)||!ln_n58_recovery_root_decode(source,&w->root,w->projection)||
       w->root.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||equal(q->operation_id,w->root.state.semantic_id)||
       equal(q->operation_id,w->root.state.operation_id))return LN_N58_BOOT_CHANGE_REFUSED;
    if(w->root.native_ownership&&w->root.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE)
        return LN_N58_BOOT_CHANGE_REFUSED;
    enum ln_n58_boot_change_result applied=ln_n58_boot_change_apply_progress(&w->root.state,q,image,bytes,progress,context);
    if(applied!=LN_N58_BOOT_CHANGE_PREPARED)return applied;
    if(w->root.state.generation>=UINT64_MAX-1u)return LN_N58_BOOT_CHANGE_REFUSED;
    w->root.state.generation++;
    for(unsigned n=0;n<32;n++){
        w->root.state.previous_sha256[n]=q->expected_root_sha256[n];
        w->root.state.operation_id[n]=w->root.state.semantic_id[n]=q->operation_id[n];
    }
    return ln_n58_recovery_root_encode(&w->root,out,w->projection)?LN_N58_BOOT_CHANGE_PREPARED:LN_N58_BOOT_CHANGE_REFUSED;
}
enum ln_n58_boot_change_result ln_n58_recovery_boot_prepare(const uint8_t *source,
    const struct ln_n58_boot_change *q,const uint8_t *image,unsigned bytes,
    struct ln_n58_recovery_boot_work *w,uint8_t *out){
    return ln_n58_recovery_boot_prepare_progress(source,q,image,bytes,w,out,0,0);
}
