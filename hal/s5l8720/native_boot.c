#include "native_boot.h"
#include "startup_trace.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "linnet_build.h"
#include "linnet_target.h"
#include "hal/api/platform.h"
#include "hal/arm1176/state.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/sha256.h"
#include "targets/nano4g-n58s/bootstrap/recovery_installation.h"
#include "targets/nano4g-n58s/bootstrap/native_recovery_update.h"
extern const uint8_t ln_start[],__image_end[],__bss_end[];
static const uint8_t receipt_magic[8]={'L','N','N','4','B','O','K','1'};
static const uint8_t own_build[32]=LINNET_BUILD_ID_BYTES;
/* Emitted only by the native-storage OS, never the legacy reader candidate. */
static const struct {
    uint8_t magic[8];uint32_t abi,bytes,target,flags;uint8_t build[32];uint32_t reserved[2];
} native_abi __attribute__((used,section(".native_boot_abi")))={
    {'L','N','N','4','O','S','R','4'},1,64,1285,1,LINNET_BUILD_ID_BYTES,{0,0}};
_Static_assert(sizeof(native_abi)==64,"Native OS ABI descriptor size");
static const uint32_t recovery_loader[] __attribute__((used,section(".native_boot_abi"))) =
    {0x344e4e4cu,0x314c524fu,1u,24u,1285u,0u}; /* LNN4ORL1 */
static bool retained,paired_recovery;
bool ln_n58_native_boot_paired_recovery(void){return retained&&paired_recovery;}
static struct ln_n58_native_boot_handoff accepted;
static void hash(const uint8_t *p,unsigned bytes,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,out);
}
static bool source_matches(const struct ln_n58_native_boot_handoff *h,uint8_t *fallback_sha256){
    const volatile uint32_t *saved=(const volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x100u);
    if(saved[0]!=0x31524e4cu||saved[1]!=0x22000050u||saved[2]!=h->source_bytes||saved[3]!=h->source_crc)return false;
    const uint8_t *source=(const uint8_t *)(uintptr_t)saved[1];
    if(ln_crc32(source,h->source_bytes)!=h->source_crc)return false;
    uint8_t digest[32];hash(source,h->source_bytes,digest);
    struct ln_n58_recovery_installation installation;
    if(!ln_bytes_equal(digest,h->source_sha256,32)||
       !ln_n58_recovery_installation_find(source,h->source_bytes,&installation)||
       !ln_bytes_equal(installation.id,h->installation_id,32))return false;
    if(fallback_sha256)for(unsigned n=0;n<32u;n++)fallback_sha256[n]=installation.recovery_sha256[n];
    return true;
}
static _Noreturn void refused(void){
    const volatile uint32_t *saved=(const volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x100u);
    if(ln_arm1176_physical_entry_ready()&&saved[0]==0x31524e4cu&&saved[1]==0x22000050u&&
       saved[2]>=256&&saved[2]<=0xffb0u&&ln_crc32((const void *)(uintptr_t)saved[1],saved[2])==saved[3]){
        /* This is a refused warm entry, not a completed Return2 certificate. */
        ln_arm1176_barrier();((void (*)(uint32_t))(uintptr_t)saved[1])(1u);
    }
    ln_platform_hardware_reset();
}
void ln_n58_native_boot_admit(void){
    ln_n58_startup_trace(1,0,0,0);
    /* No writable static object may be used here: BSS still belongs to the
     * previous executable and executing DATA must remain unchanged for hashing. */
    uint8_t wire[512],receipt[64]={0},digest[32],fallback[32];
    const volatile uint8_t *saved=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x380u);
    for(unsigned n=0;n<512;n++)wire[n]=saved[n];
    struct ln_n58_native_boot_handoff h;
    if(!ln_arm1176_physical_entry_ready()||!ln_n58_native_boot_handoff_decode(wire,&h)||
       !ln_bytes_equal(h.image_header+36,own_build,32)||
       (uintptr_t)ln_start!=LINNET_LOAD_ADDRESS||(uintptr_t)__image_end<(uintptr_t)ln_start||
       !source_matches(&h,fallback))refused();
    unsigned linked=(unsigned)((uintptr_t)__image_end-(uintptr_t)ln_start),bytes=h.image_bytes-128u;
    if(bytes!=linked){
        const uint8_t *recovery;
        struct ln_image_info info;
        /* A paired Recovery lives only in the authenticated on-flash slot.
         * Its copy in the OS's future BSS must be verified before BSS is cleared. */
        if(bytes<linked||bytes>(uintptr_t)__bss_end-(uintptr_t)ln_start||
           !ln_n58_native_recovery_update_tail(__image_end,bytes-linked,fallback,&recovery,&info))refused();
    }
    uint32_t crc=ln_crc32(ln_start,h.image_bytes-128u);
    if(crc!=ln_read_le32(h.image_header+32))refused();
    struct ln_sha256 sha;ln_sha256_init(&sha);ln_sha256_update(&sha,h.image_header,128);
    ln_sha256_update(&sha,ln_start,h.image_bytes-128u);ln_sha256_finish(&sha,digest);
    if(!ln_bytes_equal(digest,h.image_sha256,32))refused();
    for(unsigned n=0;n<8;n++)receipt[n]=receipt_magic[n];hash(wire,512,receipt+8);
    uint32_t control,cpuid;
    __asm__ volatile("mrc p15,0,%0,c1,c0,0\nmrc p15,0,%1,c0,c0,0":"=r"(control),"=r"(cpuid));
    ln_write_le32(receipt+40,crc);ln_write_le32(receipt+44,h.image_bytes);
    ln_write_le32(receipt+48,control);ln_write_le32(receipt+52,cpuid);ln_write_le32(receipt+56,bytes==linked?1u:3u);
    ln_write_le32(receipt+60,ln_crc32(receipt,60));
    volatile uint8_t *out=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x580u);
    for(unsigned n=0;n<8;n++)out[n]=0;
    for(unsigned n=8;n<64;n++)out[n]=receipt[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)out[n]=receipt[n];ln_arm1176_barrier();
    ln_n58_startup_trace(2,0,0,0);
}
bool ln_n58_native_boot_snapshot(struct ln_n58_native_boot_handoff *out){
    if(!out)return false;
    if(retained){*out=accepted;return true;}
    uint8_t wire[512],receipt[64],digest[32];
    const volatile uint8_t *saved=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x380u);
    for(unsigned n=0;n<512;n++)wire[n]=saved[n];
    volatile uint8_t *proof=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x580u);
    for(unsigned n=0;n<64;n++)receipt[n]=proof[n];
    struct ln_n58_native_boot_handoff h;
    unsigned flags=ln_read_le32(receipt+56);
    if(!ln_bytes_equal(receipt,receipt_magic,8)||(flags!=1u&&flags!=3u)||
       ln_read_le32(receipt+60)!=ln_crc32(receipt,60)||ln_read_le32(receipt+48)&0x10001085u||
       (ln_read_le32(receipt+52)&0xff0ffff0u)!=0x410fb760u||
       !ln_n58_native_boot_handoff_decode(wire,&h)||!ln_bytes_equal(h.image_header+36,own_build,32)||
       ln_read_le32(receipt+40)!=ln_read_le32(h.image_header+32)||ln_read_le32(receipt+44)!=h.image_bytes||
       !source_matches(&h,0))return false;
    hash(wire,512,digest);if(!ln_bytes_equal(digest,receipt+8,32))return false;
    accepted=h;retained=true;paired_recovery=flags==3u;
    for(unsigned n=0;n<8;n++)proof[n]=0;
    ln_arm1176_barrier();ln_n58_startup_trace(3,0,0,0);*out=accepted;return true;
}
#else
void ln_n58_native_boot_admit(void){}
bool ln_n58_native_boot_paired_recovery(void){return false;}
bool ln_n58_native_boot_snapshot(struct ln_n58_native_boot_handoff *out){(void)out;return false;}
#endif
