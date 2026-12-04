/* N58 Timer E register/clock facts: pinned S5L8720 reference and local
 * gate-isolation captures. Admit only the oscillator RTIME profile. Native
 * qualification measures the nominal 1 MHz counter independently; the Nano
 * clock rate is not inferred from Classic's ECLK settings.
 * No PMU rail, PLL, MIU or interrupt-controller configuration is changed. */
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define TIMER(o) REG(0x3c7000a0u+(o))
#define APB_GATE (1u<<24)
#define SOURCE_GATE (1u<<2)
/* Local continuous-run observation: after the first 32-bit counter rollover,
 * CON bit 20 reads high while the counter continues at the measured rate.
 * Its precise role remains unqualified. Admit that observed readback bit
 * without clearing it or enabling IRQs; other configuration stays exact. */
#define OBSERVED_WRAP_READBACK (1u<<20)
extern bool ln_n58_memory_available(void);
static bool initialized;
static uint32_t status,time_origin;
static bool accessible(void){return !(REG(0x3c50004cu)&APB_GATE)&&!(REG(0x3c50006cu)&SOURCE_GATE);}
static bool configuration(void){
    return accessible()&&(REG(0x3c500010u)>>16)==0&&
           (TIMER(0)&~OBSERVED_WRAP_READBACK)==0x40&&
           TIMER(0x10)==11&&TIMER(8)==UINT32_MAX;
}
static bool moving(void){
    uint32_t first=TIMER(0x14);
    for(unsigned budget=0;budget<100000;budget++)if(TIMER(0x14)!=first)return true;
    return false;
}
bool ln_s5l8720_time_init(void){
    if(initialized){status=configuration()&&moving()?1:68;return status==1;}
    status=64;
    if((REG(0x3c500010u)>>16)!=0)return false;
    status=65;
    if(!ln_arm1176_runtime_ready()||!ln_n58_memory_available())return false;
    uint32_t gate1=REG(0x3c50004cu),gate4=REG(0x3c50006cu);
    bool owned=(gate1&APB_GATE)&&(gate4&SOURCE_GATE);
    REG(0x3c50004cu)=gate1&~APB_GATE;
    REG(0x3c50006cu)=gate4&~SOURCE_GATE;
    ln_arm1176_barrier();status=66;
    if(!accessible())goto fail;
    if(configuration()&&moving()){time_origin=TIMER(0x14);initialized=true;status=1;return true;}
    /* An already clocked but different configuration may have another owner.
     * Only the fully gated starting state admits a new native time source. */
    status=67;if(!owned)goto fail;
    TIMER(4)=0;TIMER(0)=0x40;TIMER(0x10)=11;TIMER(8)=UINT32_MAX;TIMER(4)=3;
    ln_arm1176_barrier();status=68;
    if(!configuration()||!moving()){TIMER(4)=0;goto fail;}
    time_origin=TIMER(0x14);initialized=true;status=1;return true;
fail:
    REG(0x3c50004cu)=(REG(0x3c50004cu)&~APB_GATE)|(gate1&APB_GATE);
    REG(0x3c50006cu)=(REG(0x3c50006cu)&~SOURCE_GATE)|(gate4&SOURCE_GATE);
    return false;
}
/* Timer E can survive a warm reload at any counter value. Each executive
 * starts its own wrapping epoch; zero-initialized startup deadlines must not
 * become future deadlines merely because the inherited counter is >=2^31.
 * Repeated admission checks retain this origin and never reset hardware. */
uint32_t ln_s5l8720_time_us(void){return initialized&&accessible()?TIMER(0x14)-time_origin:0;}
bool ln_s5l8720_delay_us(uint32_t microseconds){
    if(!initialized||microseconds>1000000u||!configuration())return false;
    uint32_t first=TIMER(0x14),budget=(microseconds+1000u)*128u;
    do{if(TIMER(0x14)-first>=microseconds)return true;}while(--budget);
    return false;
}
static void put(uint8_t *p,uint32_t v){for(unsigned n=0;n<4;n++)p[n]=(uint8_t)(v>>(8*n));}
void ln_s5l8720_time_snapshot(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','T','I','M','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    put(out+8,status);put(out+12,initialized);put(out+16,REG(0x3c50004cu));
    put(out+20,REG(0x3c50006cu));put(out+24,REG(0x3c500010u));
    if(accessible()){
        put(out+28,TIMER(0));put(out+32,TIMER(4));put(out+36,TIMER(0x10));
        put(out+40,TIMER(8));put(out+44,TIMER(0x14));
    }
}
