/* Single build-pinned development candidate, deliberately separate from
 * normal LNOS/A-B Boot state. No NAND writes, attempts or health claims. */
#include <stdint.h>
#include <stdbool.h>
#include "development_image.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/sha256.h"
#include "hal/arm1176/state.h"
#include "hal/s5l8720/memory_layout.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
_Static_assert(LN_N58_HANDOFF_START>LN_N58_HANDOFF_STACK&&
    LN_N58_HANDOFF_START+LN_N58_DEVELOPMENT_HANDOFF_BYTES<=0x22030000u,"Development SRAM handoff bounds");
static const uint8_t expected[128]=LINNET_N58_DEVELOPMENT_HEADER;
extern const uint8_t ln_n58_development_enter_begin[],ln_n58_development_enter_end[];
extern bool ln_n58_memory_available(void);
static uint32_t word(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void barrier(void){uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");}
bool ln_n58_development_header(const uint8_t *p){
    unsigned different=0;for(unsigned n=0;n<128;n++)different|=p[n]^expected[n];return !different;
}
bool ln_n58_development_validate(const uint8_t *p,uint32_t bytes,struct ln_image_info *info){
    if(bytes!=128u+word(expected+24)||!ln_n58_development_header(p)||
       ln_crc32(p+128,bytes-128)!=word(expected+28))return false;
    struct ln_sha256 hash;uint8_t digest[32];ln_sha256_init(&hash);
    ln_sha256_update(&hash,p+128,bytes-128);ln_sha256_finish(&hash,digest);
    unsigned different=0;for(unsigned n=0;n<32;n++)different|=digest[n]^expected[64+n];
    if(different)return false;
    *info=(struct ln_image_info){.profile=0,.payload_size=bytes-128,
        .load_address=0x08000000u,.entry_address=0x08000000u};
    for(unsigned n=0;n<32;n++)info->build_id[n]=expected[32+n];return true;
}
static bool wait(uint32_t address,uint32_t mask,uint32_t value){
    for(unsigned budget=0;budget<2000000u;budget++)if((REG(address)&mask)==value)return true;
    return false;
}
static bool fallback_valid(uint32_t *verified_entry){
    const volatile uint32_t *r=(const volatile uint32_t *)(uintptr_t)0x09fff180u;
    uint32_t magic=r[0],source=r[1],bytes=r[2],crc=r[3],entry=r[4];
    if(magic!=0x3142464eu||source!=0x22000050u||bytes<4u||bytes>0xffb0u||
       entry<source||entry-source>bytes-4u||(entry&3u)||
       ln_crc32((const void *)(uintptr_t)source,bytes)!=crc)return false;
    *verified_entry=entry;return true;
}
_Noreturn void ln_n58_development_fallback(void){
    uint32_t entry;
    if(ln_n58_memory_available()&&fallback_valid(&entry)){
        barrier();((void (*)(void))(uintptr_t)entry)();
    }
    REG(0x3c800000u)=0x100000u;for(;;)__asm__ volatile("nop");
}
_Noreturn void ln_n58_development_boot(void){
    const uint8_t *const image=(const uint8_t *)(uintptr_t)0x08800000u;
    struct ln_image_info info;uint32_t stub=(uint32_t)(ln_n58_development_enter_end-ln_n58_development_enter_begin);
    uint32_t recovery_entry;
    if(!ln_arm1176_physical_entry_ready()||!ln_n58_memory_available()||!fallback_valid(&recovery_entry)||
       !stub||stub>LN_N58_DEVELOPMENT_HANDOFF_BYTES||
       !ln_n58_development_validate(image,128u+word(expected+24),&info))ln_n58_development_fallback();
    __asm__ volatile("msr cpsr_c,#0xd3":::"memory");
    /* The bootstrap has no panel, wheel, motion, timer IRQ or watchdog owner.
     * Stop its only DMA owner before overwriting the SDRAM executive. */
    REG(0x38400804u)|=2u;REG(0x38400018u)=0;barrier();
    if(!wait(0x38400010u,1u<<31,1u<<31))ln_n58_development_fallback();
    REG(0x38400010u)=1;
    if(!wait(0x38400010u,1,0)||!wait(0x38400010u,1u<<31,1u<<31))ln_n58_development_fallback();
    REG(0x38400008u)&=~0x21u;barrier();
    if((REG(0x38400900u)&(1u<<31))||(REG(0x38400b00u)&(1u<<31)))ln_n58_development_fallback();
    for(unsigned n=0;n<100000u;n++)__asm__ volatile("nop");
    volatile uint8_t *destination=(volatile uint8_t *)(uintptr_t)LN_N58_HANDOFF_START;
    for(unsigned n=0;n<stub;n++)destination[n]=ln_n58_development_enter_begin[n];
    barrier();
    for(unsigned n=0;n<stub;n++)if(destination[n]!=ln_n58_development_enter_begin[n])ln_n58_development_fallback();
    barrier();uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c5,0\nmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
    ((void (*)(const uint8_t *,uint32_t,uint32_t,uint32_t))(uintptr_t)destination)(
        image+128,info.payload_size,info.entry_address,word(expected+28));
    ln_n58_development_fallback();
}
