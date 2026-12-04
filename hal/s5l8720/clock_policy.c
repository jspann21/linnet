/* Original fixed-clock ownership policy. Register locations are S5L8720
 * facts. No PLL/divider, voltage, lock flag, peripheral gate or pin is written.
 * Runtime data-cache policy and Timer E have their separate owners. */
#include "clock_policy.h"
#include "hal/arm1176/state.h"
#define READ(address) (*(const volatile uint32_t *)(uintptr_t)(address))
extern bool ln_n58_memory_available(void);
static const uint32_t offsets[]={0,4,0x20,0x24,0x28,0x40,0x44};
static uint32_t baseline[7],last_error,refusals;
static bool admitted;
static void profile(uint32_t out[7]){
    for(unsigned n=0;n<7;n++)out[n]=READ(0x3c500000u+offsets[n]);
}
static bool same(const uint32_t a[7],const uint32_t b[7]){
    for(unsigned n=0;n<7;n++)if(a[n]!=b[n])return false;
    return true;
}
static bool refuse(uint32_t error){last_error=error;refusals++;return false;}
bool ln_n58_clock_policy_init(void){
    if(!ln_arm1176_physical_entry_ready()||!ln_n58_memory_available())return refuse(3);
    uint32_t first[7],second[7];profile(first);ln_arm1176_barrier();profile(second);
    if(!same(first,second)||(admitted&&!same(first,baseline)))return refuse(4);
    if(!admitted){for(unsigned n=0;n<7;n++)baseline[n]=first[n];admitted=true;}
    last_error=0;return true;
}
bool ln_n58_clock_preserve(uint32_t hz){
    if(!admitted)return refuse(1);
    if(hz)return refuse(2);
    if(!ln_arm1176_runtime_ready()||!ln_n58_memory_available())return refuse(3);
    uint32_t current[7];profile(current);
    if(!same(current,baseline))return refuse(4);
    last_error=0;return true;
}
uint32_t ln_n58_clock_policy_error(void){return last_error;}
void ln_n58_clock_policy_diagnostics(uint32_t out[14]){
    if(!out)return;
    uint32_t current[7];profile(current);
    out[0]=admitted;out[1]=last_error;out[2]=refusals;out[3]=admitted&&same(current,baseline);
    for(unsigned n=0;n<7;n++)out[4+n]=baseline[n];
    out[11]=ln_arm1176_runtime_ready();out[12]=ln_n58_memory_available();
    out[13]=0; /* No frequency transition or write authority. */
}
