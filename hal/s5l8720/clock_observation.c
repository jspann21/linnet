/* Original passive N58 observations. Register locations: pinned S5L8720
 * hardware reference, s5l87xx.h clock-manager and GPIO register definitions.
 * GPIO4.6 is only a candidate codec-reset wiring fact. No gated I2S registers
 * or FIFO/event ports are read, and no Classic I2S gate alias is assumed. */
#include "clock_observation.h"
#include "hal/arm1176/state.h"
#include "timer.h"
#define READ(address) (*(const volatile uint32_t *)(uintptr_t)(address))
bool ln_n58_clock_observation(unsigned selector,uint32_t out[14]){
    if(!out)return false;
    for(unsigned n=0;n<14;n++)out[n]=0;
    if(selector>1||!ln_arm1176_runtime_ready())return false;
    if(!selector){
        static const uint32_t offsets[]={0,4,8,12,16,20,32,36,40,64,68,72,76,108};
        for(unsigned n=0;n<14;n++)out[n]=READ(0x3c500000u+offsets[n]);
    }else{
        out[0]=READ(0x3c500058u);out[1]=READ(0x3c500068u);
        out[6]=ln_s5l8720_time_us();
        out[2]=READ(0x3cf00080u);out[3]=READ(0x3cf00084u);
        out[4]=(out[2]>>24)&15u;out[5]=(out[3]>>6)&1u;
        out[7]=ln_s5l8720_time_us();
        /* Remaining words stay zero: no routing, part or frequency claim. */
    }
    return true;
}
