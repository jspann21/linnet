/* Passive native-core admission evidence. No clock, timer, cache or vector
 * setting is changed. A gated timer is reported inaccessible, never read.
 * CP15 register encodings: ARM1176JZF-S TRM, ARM DDI 0301H. */
#include <stdint.h>
#include "boot/include/linnet_bytes.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#ifdef LINNET_N58_NATIVE_IRQ_INFO
#include "hal/s5l8720/irq.h"
void ln_n58_native_irq_probe(uint8_t out[64]){
    bool known=ln_s5l8720_irq_identify();
    struct ln_s5l8720_irq_status s;ln_s5l8720_irq_snapshot(&s);
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','V','I','C','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={known?1u:64u,s.peripheral_id[0],s.cell_id[0],
        s.peripheral_id[1],s.cell_id[1],s.initialized,s.enabled[0],s.enabled[1],
        s.last_pending[0],s.last_pending[1]};
    for(unsigned n=0;n<10;n++)ln_write_le32(out+8+4*n,words[n]);
}
#endif
void ln_n58_native_platform_probe(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','C','P','U','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    uint32_t cpu,cache,control,vectors;
    __asm__ volatile("mrc p15,0,%0,c0,c0,0":"=r"(cpu));
    __asm__ volatile("mrc p15,0,%0,c0,c0,1":"=r"(cache));
    __asm__ volatile("mrc p15,0,%0,c1,c0,0":"=r"(control));
    __asm__ volatile("mrc p15,0,%0,c12,c0,0":"=r"(vectors));
    ln_write_le32(out+8,cpu);ln_write_le32(out+12,cache);
    ln_write_le32(out+16,control);ln_write_le32(out+20,vectors);
    uint32_t gate1=REG(0x3c50004cu),gate4=REG(0x3c50006cu);
    ln_write_le32(out+24,gate1);ln_write_le32(out+28,gate4);
    ln_write_le32(out+32,REG(0x3c500010u));
    if((gate1&(1u<<24))||(gate4&(1u<<2)))return;
    ln_write_le32(out+36,1);
    ln_write_le32(out+40,REG(0x3c7000a0u));ln_write_le32(out+44,REG(0x3c7000a4u));
    ln_write_le32(out+48,REG(0x3c7000b0u));ln_write_le32(out+52,REG(0x3c7000a8u));
    ln_write_le32(out+56,REG(0x3c7000b4u));ln_write_le32(out+60,REG(0x3c7000b4u));
}
