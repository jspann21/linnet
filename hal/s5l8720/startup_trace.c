#include "startup_trace.h"
#include "memory_layout.h"
#include "linnet_build.h"
#include "linnet_target.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
#include "hal/arm1176/state.h"
volatile uint32_t ln_n58_executive_boundary;
void ln_n58_startup_trace(uint32_t stage,uint32_t a,uint32_t b,uint32_t c){
    /* No BSS dependency: callable before executing-image admission/clearing.
     * Mailbox is uncached under the owned MMU and disjoint from NBH1/BOK1. */
    uint8_t wire[128]={0};
    const uint8_t magic[8]={'L','N','N','4','S','U','P','1'};
    const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    for(unsigned n=0;n<32;n++)wire[8+n]=build[n];
    ln_write_le32(wire+40,stage);ln_write_le32(wire+44,a);
    ln_write_le32(wire+48,b);ln_write_le32(wire+52,c);
    uint32_t control,flags,pc,sp;
    __asm__ volatile("mrc p15,0,%0,c1,c0,0\nmrs %1,cpsr\nmov %2,pc\nmov %3,sp":
                     "=r"(control),"=r"(flags),"=r"(pc),"=r"(sp));
    ln_write_le32(wire+56,control);ln_write_le32(wire+60,flags);
    ln_write_le32(wire+64,pc);ln_write_le32(wire+68,sp);
    const volatile uint8_t *handoff=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x380u);
    for(unsigned n=0;n<4;n++)wire[72+n]=handoff[20+n];
    ln_write_le32(wire+124,ln_crc32(wire,124));
    volatile uint8_t *out=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x600u);
    uint8_t previous[128];for(unsigned n=0;n<128;n++)previous[n]=out[n];
    bool same=true;
    for(unsigned n=0;n<40;n++)if(previous[n]!=wire[n])same=false;
    for(unsigned n=72;n<76;n++)if(previous[n]!=wire[n])same=false;
    if(same&&ln_read_le32(previous+124)==ln_crc32(previous,124)){
        /* Retain the immediately preceding boundary when panic records its
         * reason. A new image/attempt cannot authenticate an old history. */
        for(unsigned n=0;n<8;n++)out[128+n]=0;
        for(unsigned n=8;n<128;n++)out[128+n]=previous[n];
        ln_arm1176_barrier();
        for(unsigned n=0;n<8;n++)out[128+n]=previous[n];
        ln_arm1176_barrier();
    }
    for(unsigned n=0;n<8;n++)out[n]=0;
    for(unsigned n=8;n<128;n++)out[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)out[n]=wire[n];ln_arm1176_barrier();
    if(stage==254u||stage==250u){
        /* Keep the watchdog PC and its immediately preceding owner boundary
         * across a later installed startup. Ordinary trace updates deliberately
         * leave this separate diagnostic record unchanged. Publish magic last;
         * both the header and complete pair have independent CRCs. */
        uint8_t header[32]={0};
        const uint8_t fault_magic[8]={'L','N','N','4',stage==254u?'F':'P',stage==254u?'L':'N',stage==254u?'T':'C','1'};
        for(unsigned n=0;n<8;n++)header[n]=fault_magic[n];
        ln_write_le32(header+8,1);ln_write_le32(header+12,288);
        ln_write_le32(header+16,ln_crc32((const void *)(uintptr_t)out,256));
        ln_write_le32(header+20,ln_read_le32(wire+72));
        ln_write_le32(header+28,ln_crc32(header,28));
        /* A later watchdog in the panic loop must not replace panic evidence. */
        volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+(stage==254u?0x800u:0x920u));
        for(unsigned n=0;n<8;n++)saved[n]=0;
        for(unsigned n=8;n<32;n++)saved[n]=header[n];
        for(unsigned n=0;n<256;n++)saved[32+n]=out[n];
        ln_arm1176_barrier();for(unsigned n=0;n<8;n++)saved[n]=header[n];ln_arm1176_barrier();
    }
}
