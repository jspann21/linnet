/* Private read-only Root4-before-FAT loader. Uses existing INS2, Root4 and LNOS
 * contracts. No maintenance, persistent write, normal Boot or OS admission.
 * The retained SRAM source has stopped USB before entering this executive. */
#include "recovery_region.h"
#include "startup_selection.h"
#include "recovery_scan.h"
#include "recovery_load.h"
#include "volume_raw_source.h"
#include "boot_page.h"
#include "nand_policy.h"
#include "native_boot_handoff.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include "hal/arm1176/state.h"
#include "hal/s5l8720/memory_layout.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
extern bool ln_n58_memory_available(void),ln_n58_nand_dma_idle(void);
extern void ln_n58_nand_identify(uint8_t out[64]);
extern void ln_n58_volume_begin(void),ln_n58_volume_poll(void),ln_n58_volume_status(uint8_t out[64]);
extern uint32_t ln_n58_volume_pages(void);
extern void ln_n58_filesystem_poll(void),ln_n58_filesystem_status(uint8_t out[64]);
extern bool ln_n58_filesystem_image_request(unsigned action);
extern void ln_n58_filesystem_image_status(uint8_t out[64]);
extern bool ln_n58_filesystem_startup_read(const char *path,uint8_t *bytes,unsigned count,unsigned *size);
extern void ln_n58_filesystem_abort(void),ln_n58_volume_abort(void);
extern const uint8_t ln_n58_development_enter_begin[],ln_n58_development_enter_end[];
static struct {
    struct ln_n58_recovery_installation installation;
    struct ln_n58_journal_root hardware;
    struct ln_n58_recovery_root membership,candidate;
    struct ln_n58_recovery_region region;
    struct ln_n58_recovery_scan maps;
    struct ln_n58_recovery_source source;
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    struct ln_n58_recovery_load_work load;
    struct ln_n58_recovery_load_result result;
    uint8_t map[LN_N58_RECOVERY_MAP_MAX],projection[4096],logical[1536],fragment[1404],ids[64];
} work __attribute__((section(".dram.filesystem"),aligned(32)));
static uintptr_t shell_entry,apple_entry;
static unsigned hold;
static unsigned reason;
static bool raw_owned;
#ifdef LINNET_N58_GUARDED_STARTUP_DISPLAY
extern bool ln_n58_startup_splash_begin(void),ln_n58_startup_splash_close(void);
#else
static bool ln_n58_startup_splash_close(void){return true;}
#endif

static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool ff(const uint8_t *p,unsigned n){for(unsigned k=0;k<n;k++)if(p[k]!=255u)return false;return true;}
static _Noreturn void reset(void){REG(0x3c800000u)=0x100000u;for(;;)__asm__ volatile("nop");}
static bool idle(void){return !work.source.active&&!work.source.unsafe_latched&&ln_n58_nand_dma_idle();}
static bool release(void){
    if(!idle())return false;
    if(raw_owned){if(!ln_n58_volume_raw_source_close(&work.source))return false;raw_owned=false;}
    return true;
}
static _Noreturn void refuse(void){
    if(!ln_n58_startup_splash_close()||!release()||!shell_entry||!ln_arm1176_physical_entry_ready())reset();
    ((void (*)(unsigned))shell_entry)(reason);reset();
}
static bool callbacks(uintptr_t apple,uintptr_t shell){
    const volatile uint32_t *r=(const volatile uint32_t *)(uintptr_t)0x09fff100u;
    const volatile uint32_t *f=(const volatile uint32_t *)(uintptr_t)0x09fff180u;
    uint32_t source=r[1],bytes=r[2],crc=r[3];
    if(r[0]!=0x31524e4cu||source!=0x22000050u||bytes<256u||bytes>0xffb0u||
       (apple&3u)||(shell&3u)||apple<source||shell<source||
       apple-source>bytes-4u||shell-source>bytes-4u||
       f[0]!=0x3142464eu||f[1]!=source||f[2]!=bytes||f[3]!=crc||f[4]!=shell||
       ln_crc32((const uint8_t *)(uintptr_t)source,bytes)!=crc)return false;
    shell_entry=shell;apple_entry=apple;
    return ln_n58_recovery_installation_find((const uint8_t *)(uintptr_t)source,bytes,&work.installation);
}
static bool hardware(void){
    ln_n58_nand_identify(work.ids);
    if(!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned ce=0;ce<4;ce++){
        const uint8_t *id=work.ids+16u*ce+4;
        if(ln_read_le32(work.ids+16u*ce)){work.source.unsafe_latched=true;return false;}
        if(ff(id,12)||
           (ce&&!equal(work.ids+4,id,12)))return false;
        for(unsigned k=0;k<12;k++)work.hardware.chip_id[ce][k]=id[k];
    }
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==ln_read_le32(work.ids+4)){
            if(profile)return false;profile=ln_n58_nand_profiles+n;
        }
    if(!profile)return false;
    work.hardware.physical_blocks=profile->blocks;work.hardware.physical_bytes=4096u+profile->spare;
    if(!ln_n58_volume_raw_source_open(&work.source,&work.hardware,1u))return false;
    raw_owned=true;return true;
}
static bool read_page(unsigned ce,unsigned row){
    if(!idle()||!raw_owned||!work.source.read)return false;
    work.source.active=true;
    enum ln_n58_recovery_read_result r=work.source.read(work.source.context,ce,row,
        work.load.raw,work.hardware.physical_bytes);
    if(r!=LN_N58_RECOVERY_READ_IDLE){
        if(r!=LN_N58_RECOVERY_READ_FAILED)work.source.unsafe_latched=true;
        work.source.active=false;return false;
    }
    /* The callback may not clear its caller's lifetime fence. */
    if(!work.source.active){work.source.unsafe_latched=true;return false;}
    work.source.active=false;return idle();
}
static bool roots(void){
    unsigned found=0;
    for(unsigned ce=0;ce<4;ce++)for(unsigned row=0;row<128;row++){
        if(!read_page(ce,row))return false;
        if(ff(work.load.raw,work.hardware.physical_bytes)||
           ln_n58_boot_page_decode(work.load.raw,work.hardware.physical_bytes,true,work.logical)<0)continue;
        unsigned member=ln_read_le32(work.logical+16);
        if(member>=3u||!ln_n58_recovery_root_frame_record(work.logical,member,&work.candidate,work.projection))continue;
        const struct ln_n58_recovery_root *r=&work.candidate;
        if(!r->native_ownership||r->state.physical_blocks!=work.hardware.physical_blocks||
           r->state.physical_bytes!=work.hardware.physical_bytes||
           !equal(r->state.chip_id,work.hardware.chip_id,sizeof(work.hardware.chip_id))||
           !ln_n58_recovery_installation_matches(&work.installation,r)||r->state.anchor_bank[member]!=ce||
           row<(r->state.apple_bytes+1535u)/1536u||
           (found&&!ln_n58_recovery_root_same_membership(&work.membership,r)))return false;
        if(!found)work.membership=*r;found++;
    }
    if(!found||!ln_n58_recovery_region_begin(&work.region,&work.membership,1u,work.projection))return false;
    for(unsigned role=0;role<4;role++)for(unsigned row=0;row<128;row++){
        unsigned ce=role?work.membership.state.anchor_bank[role-1u]:work.membership.state.primary_bank;
        if(!read_page(ce,row)||!ln_n58_recovery_region_page(&work.region,1u,role,row,LN_N58_REGION_READ,
            work.load.raw,work.logical,work.projection))return false;
    }
    return ln_n58_recovery_region_finish(&work.region,1u)&&(work.region.prefix_good&1u)&&
        (work.region.prefix_good&14u)&&!work.region.primary_tail_bad;
}
static bool physical_image(void){
    if(!ln_n58_recovery_root_scan_map(&work.region.scan,1u,&work.policy,&work.reference)||
       !ln_n58_recovery_scan_begin(&work.maps,&work.policy,&work.reference,work.region.scan.capacity,
            1u,work.map,sizeof(work.map)))return false;
    for(unsigned member=0;member<3;member++)for(unsigned ordinal=0;ordinal<work.region.scan.capacity;ordinal++){
        unsigned row=(work.region.scan.latest.state.apple_bytes+1535u)/1536u+ordinal;
        if(!read_page(work.region.scan.latest.state.anchor_bank[member],row))return false;
        bool blank=ff(work.load.raw,work.hardware.physical_bytes);
        int bits=blank?-1:ln_n58_boot_page_decode(work.load.raw,work.hardware.physical_bytes,true,work.logical);
        enum ln_n58_recovery_page p=blank?LN_N58_RECOVERY_RAW_FF:bits<0?LN_N58_RECOVERY_OTHER:
            bits?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
        if(!ln_n58_recovery_scan_page(&work.maps,1u,member,ordinal,p,work.logical,work.fragment))return false;
    }
    if(!ln_n58_recovery_scan_finish(&work.maps,1u))return false;
    for(unsigned member=0;member<3;member++)
        if(work.maps.high_water[member]!=work.region.scan.high_water[member])return false;
    return ln_n58_recovery_load(&work.installation,&work.region.scan,work.map,work.reference.bytes,
        &work.source,(uint8_t *)(uintptr_t)0x08800000u,0x00400000u,&work.load,&work.result);
}
static bool legacy_image(void){
    if(work.region.scan.latest.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||
       work.region.scan.latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||!release())return false;
    ln_n58_volume_begin();
    uint8_t status[64];
    /* A software fault must not strand the unit in an unbounded boot loop. All
     * NAND operations themselves retain their existing bounded waits. */
    unsigned budget=0x01000000u;
    while(!ln_n58_volume_pages()){
        if(!budget--)return false;ln_n58_volume_poll();
        if(!ln_n58_nand_dma_idle())return false;
        ln_n58_volume_status(status);
        if(ln_read_le32(status+8)==6u||ln_read_le32(status+12))return false;
    }
    for(;;){
        if(!budget--)return false;ln_n58_filesystem_poll();
        if(!ln_n58_nand_dma_idle())return false;
        ln_n58_filesystem_status(status);
        if(ln_read_le32(status+8)==10u||ln_read_le32(status+12))return false;
        if(ln_read_le32(status+8)==9u)break;
    }
    if(!ln_n58_filesystem_image_request(1u))return false;
    for(;;){
        if(!budget--)return false;ln_n58_filesystem_poll();
        if(!ln_n58_nand_dma_idle())return false;
        ln_n58_filesystem_image_status(status);
        if(ln_read_le32(status+8)==6u||ln_read_le32(status+12))return false;
        if(ln_read_le32(status+8)==5u)break;
    }
    if(ln_read_le32(status+20)!=work.installation.recovery_bytes)return false;
    return ln_n58_recovery_installation_image(&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
        work.installation.recovery_bytes,&work.result.image);
}
#ifdef LINNET_N58_GUARDED_STARTUP_DISPLAY
/* Thumb C still enters the existing ARM-only CP15 handoff sequence. */
__attribute__((target("arm"),noinline)) static void publish_handoff(void){
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c5,0\nmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
}
#endif
static _Noreturn void enter_payload(const uint8_t *payload,unsigned size,uintptr_t entry,uint32_t crc){
    if(!ln_n58_startup_splash_close()||!release()||!ln_arm1176_physical_entry_ready())refuse();
    unsigned bytes=(unsigned)(ln_n58_development_enter_end-ln_n58_development_enter_begin);
    if(!bytes||bytes>LN_N58_DEVELOPMENT_HANDOFF_BYTES||!(REG(0x38400010u)&(1u<<31))||
       (REG(0x38400008u)&0x21u)||(REG(0x38400900u)&(1u<<31))||(REG(0x38400b00u)&(1u<<31)))reset();
    volatile uint8_t *destination=(volatile uint8_t *)(uintptr_t)LN_N58_HANDOFF_START;
    for(unsigned n=0;n<bytes;n++)destination[n]=ln_n58_development_enter_begin[n];
    ln_arm1176_barrier();
    for(unsigned n=0;n<bytes;n++)if(destination[n]!=ln_n58_development_enter_begin[n])refuse();
#ifdef LINNET_N58_GUARDED_STARTUP_DISPLAY
    publish_handoff();
#else
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c5,0\nmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
#endif
    ((void (*)(const uint8_t *,uint32_t,uint32_t,uint32_t))(uintptr_t)destination)(
        payload,size,entry,crc);
    refuse();
}
static _Noreturn void enter(void){
    const uint8_t *const image=(const uint8_t *)(uintptr_t)0x08800000u;
    if(!ln_n58_recovery_installation_image(&work.installation,image,work.installation.recovery_bytes,
            &work.result.image))refuse();
    enter_payload(image+128,work.result.image.payload_size,work.result.image.entry_address,ln_read_le32(image+32));
}
static void closed_startup(bool apple_requested){
    if(apple_requested||hold==1u){
        if(!release())reset();
        ln_n58_filesystem_abort();ln_n58_volume_abort();
        if(!ln_n58_startup_splash_close())reset();
        ((void (*)(void))apple_entry)();refuse();
    }
    /* Recovery verifies and selects the installed OS. */
    if(!release())reset();
    ln_n58_filesystem_abort();ln_n58_volume_abort();
}
_Noreturn void ln_n58_guarded_recovery_main(unsigned saved_hold,uintptr_t apple,uintptr_t shell){
    uint8_t *p=(uint8_t *)&work;for(unsigned n=0;n<sizeof(work);n++)p[n]=0;
    bool apple_requested=saved_hold==LN_N58_RETURN_APPLE;
    hold=apple_requested?0u:saved_hold;
    if(!ln_arm1176_physical_entry_ready()||!ln_n58_memory_available())reset();
    /* The source already reset DWC and proved AHB idle. No USB server or DMA
     * starts in this runtime; only native R or the SRAM shell reconnects. */
    if(!(REG(0x38400010u)&(1u<<31)))reset();
    REG(0x38400008u)&=~0x21u;ln_arm1176_barrier();
    reason=1u;if(!callbacks(apple,shell))refuse();
#ifdef LINNET_N58_GUARDED_STARTUP_DISPLAY
    /* Display owns no NAND or startup selection. Hold/Apple retain their
     * existing route. A failed optional display must release its hardware. */
    if(!apple_requested&&hold==0u&&!ln_n58_startup_splash_begin()&&
       !ln_n58_startup_splash_close())reset();
#endif
    reason=2u;if(hold>2u||!hardware())refuse();
    reason=3u;if(!roots())refuse();
    if(work.region.scan.latest.state.flags&LN_N58_JOURNAL_ROOT_OPEN){
        reason=5u;if(!physical_image())refuse();
    }else{
        reason=4u;if(!legacy_image())refuse();
        if(ln_n58_recovery_root_scan_closed(&work.region.scan,1u))closed_startup(apple_requested);
        /* An interrupted CLOSED replication must still start exact recovery R
         * with Hold locked, so it can repair the copies without Apple entry. */
        if(hold==1u)hold=0u;
        if(hold!=0u)refuse();
    }
    reason=6u;enter();
}
