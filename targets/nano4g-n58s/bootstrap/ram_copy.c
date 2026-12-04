/* Bounded RAM copy through the existing upper-SRAM handoff. The installed
 * guarded source and INS2 remain at their original addresses. No NAND/USB
 * owner, memory initialization or Apple handoff is implemented here. */
#include <stdint.h>
#include "ram_copy_build.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/sha256.h"
#include "hal/arm1176/state.h"
extern bool ln_n58_memory_available(void);
static const volatile uint8_t parameters[32] __attribute__((aligned(4)))=LINNET_RAM_COPY_PARAMETERS;
static const volatile uint8_t payload[LINNET_RAM_COPY_CAPACITY] __attribute__((aligned(4)))=LINNET_RAM_COPY_PAYLOAD;
static const uint8_t source_sha[32]=LINNET_RAM_COPY_SOURCE_SHA;
static uint32_t word(unsigned offset){
    uint32_t value=0;for(unsigned n=0;n<4;n++)value|=(uint32_t)parameters[offset+n]<<(8*n);return value;
}
static bool source_valid(void){
    uint8_t digest[32];struct ln_sha256 hash;ln_sha256_init(&hash);
    ln_sha256_update(&hash,(const void *)(uintptr_t)0x22000050u,LINNET_RAM_COPY_SOURCE_BYTES);
    ln_sha256_finish(&hash,digest);
    for(unsigned n=0;n<32;n++)if(digest[n]!=source_sha[n])return false;
    return true;
}
_Noreturn void ln_n58_os_admit(void){
    /* A failed source check cannot execute an unauthenticated return image.
     * Use the same guarded installed restart as a refused OS entry rather
     * than leaving USB stopped until a physical reset. Never enter Apple. */
    if(!ln_arm1176_physical_entry_ready()||!source_valid()){
        *(volatile uint32_t *)(uintptr_t)0x3c800000u=0x100000u;
        for(;;)__asm__ volatile("nop");
    }
    uint8_t header[32];for(unsigned n=0;n<32;n++)header[n]=parameters[n];
    static const uint8_t magic[8]={'L','N','N','4','C','P','Y','1'};
    bool valid=true;for(unsigned n=0;n<8;n++)if(header[n]!=magic[n])valid=false;
    uint32_t offset=word(16),bytes=word(20),crc=word(24);
    valid=valid&&word(8)==1u&&word(12)==32u&&bytes&&!(bytes&3u)&&!(offset&3u)&&
        bytes<=LINNET_RAM_COPY_CAPACITY&&offset<=0x00400000u&&bytes<=0x00400000u-offset&&
        ln_crc32(header,28)==word(28)&&ln_n58_memory_available();
    if(valid){
        const uint8_t *data=(const uint8_t *)(uintptr_t)payload;
        valid=ln_crc32(data,bytes)==crc;
        if(valid){
            volatile uint32_t *out=(volatile uint32_t *)(uintptr_t)(0x08000000u+offset);
            const uint32_t *in=(const uint32_t *)(const void *)data;
            for(unsigned n=0;n<bytes/4;n++)out[n]=in[n];
            ln_arm1176_barrier();
            valid=ln_crc32((const void *)(uintptr_t)(0x08000000u+offset),bytes)==crc;
        }
    }
    /* The original guarded source treats any nonzero unrecognized argument
     * as shell-only entry. Reconnection plus independent full readback is the
     * host's proof; this return never claims a completed OS-return certificate. */
    ln_arm1176_barrier();
    ((void (*)(uint32_t))(uintptr_t)0x22000050u)(valid?1u:2u);
    for(;;)__asm__ volatile("nop");
}
