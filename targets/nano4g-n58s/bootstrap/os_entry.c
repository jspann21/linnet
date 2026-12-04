/* RAM Boot/OS admission, not a diagnostic executive. The complete native image
 * is already independently read back by the Windows host. Check its CRC and
 * hardware envelope again after DWC DMA quiescence, then enter its vectors. */
#include <stdint.h>
#include "os_entry_build.h"
#include "hal/arm1176/state.h"
#include "boot/include/linnet_boot.h"
#ifdef LINNET_NATIVE_ENTRY_PARAMETERS
/* Only this bounded data record is rebound by the prebuilt consumer. The
 * return monitor's extent and CRC remain compiled into the selected stub. */
static const volatile uint8_t entry_parameters[32] __attribute__((aligned(4)))=LINNET_NATIVE_ENTRY_PARAMETERS;
static bool native_parameters(uint32_t *bytes,uint32_t *crc){
    uint8_t wire[32];for(unsigned n=0;n<32;n++)wire[n]=entry_parameters[n];
    const uint8_t magic[8]={'L','N','N','4','R','A','M','1'};
    for(unsigned n=0;n<8;n++)if(wire[n]!=magic[n])return false;
    uint32_t words[6];for(unsigned n=0;n<6;n++){
        words[n]=0;for(unsigned k=0;k<4;k++)words[n]|=(uint32_t)wire[8+4*n+k]<<(8*k);
    }
    if(words[0]!=1||words[1]!=32||words[2]<64||words[2]>0x00400000u||
       words[4]||ln_crc32(wire,28)!=words[5])return false;
    *bytes=words[2];*crc=words[3];return true;
}
#endif
extern bool ln_n58_memory_available(void);
#ifdef LINNET_NATIVE_RETURN_RECORD
static const uint8_t return_record[128]=LINNET_NATIVE_RETURN_RECORD;
#endif
static _Noreturn void refuse(uint32_t reason,bool memory_admitted){
    /* An envelope rejection must not touch the SDRAM that failed admission.
     * The return image's bounds/CRC are pinned in this SRAM image, not read
     * from a possibly unavailable SDRAM handoff record. */
    if(memory_admitted)((volatile uint32_t *)(uintptr_t)0x09fff100u)[12]=reason;
    if(ln_crc32((const void *)(uintptr_t)0x22000050u,LINNET_NATIVE_RETURN_BYTES)==LINNET_NATIVE_RETURN_CRC){
        /* A refused warm entry must not look like a cold IMG1 start. Guarded
         * sources keep any unrecognized nonzero argument in the SRAM shell;
         * older qualified monitors ignore the argument. This is not a
         * completed native-return certificate. */
        ln_arm1176_barrier();((void (*)(uint32_t))(uintptr_t)0x22000050u)(1u);
    }
    *(volatile uint32_t *)(uintptr_t)0x3c800000u=0x100000u;
    for(;;)__asm__ volatile("nop");
}
_Noreturn void ln_n58_os_admit(void){
    volatile uint32_t *saved=(volatile uint32_t *)(uintptr_t)0x09fff100u;
#ifdef LINNET_NATIVE_ENTRY_PARAMETERS
    uint32_t image_bytes,image_crc;
    if(!native_parameters(&image_bytes,&image_crc))refuse(68,false);
#else
    const uint32_t image_bytes=LINNET_NATIVE_IMAGE_BYTES,image_crc=LINNET_NATIVE_IMAGE_CRC;
#endif
    if(!ln_arm1176_physical_entry_ready()||!ln_n58_memory_available())refuse(64,false);
    if(ln_crc32((const void *)(uintptr_t)0x08000000u,image_bytes)!=image_crc)refuse(65,true);
    if(!ln_arm1176_physical_code_publish((const void *)(uintptr_t)0x08000000u,image_bytes))refuse(66,true);
#ifdef LINNET_NATIVE_RETURN_RECORD
    /* RAM maintenance staging cannot use the omitted generic SDRAM writer.
     * Reestablish the ordinary source record here, only after both the exact
     * source CRC and complete staged image admission. Preserve C and INS2. */
    if(ln_crc32((const void *)(uintptr_t)0x22000050u,LINNET_NATIVE_RETURN_BYTES)!=LINNET_NATIVE_RETURN_CRC)refuse(69,true);
    volatile uint8_t *destination=(volatile uint8_t *)(uintptr_t)saved;
    for(unsigned n=0;n<128;n++)destination[n]=return_record[n];
#endif
    saved[12]=1;ln_arm1176_barrier();
    ((void (*)(void))(uintptr_t)0x08000000u)();refuse(67,true);
}
