/* Original bounded ARM1176 cycle measurement. ARM DDI0301H sections3.2.51..54
 * define CP15 c15,c12 PMNC/CCNT/count0/count1. This is not the ARMv7 PMU ABI.
 * Require an unused monitor; never clear inherited flags, reset an inherited
 * counter, or enable performance interrupts. All time/cycle deltas are unsigned. */
#include "performance.h"
#include "state.h"
static uint32_t observation[14];
#define PMNC_KNOWN 0x0fffff79u /* Exclude UNP/SBZ bits31:28/7 and reset-on-write C/P. */
static uint32_t pmnc(void){uint32_t v;__asm__ volatile("mrc p15,0,%0,c15,c12,0":"=r"(v));return v;}
static void control(uint32_t v){__asm__ volatile("mcr p15,0,%0,c15,c12,0"::"r"(v):"memory");}
static uint32_t cycles(void){uint32_t v;__asm__ volatile("mrc p15,0,%0,c15,c12,1":"=r"(v));return v;}
static uint32_t event0(void){uint32_t v;__asm__ volatile("mrc p15,0,%0,c15,c12,2":"=r"(v));return v;}
static uint32_t event1(void){uint32_t v;__asm__ volatile("mrc p15,0,%0,c15,c12,3":"=r"(v));return v;}
static void set_cycles(uint32_t v){__asm__ volatile("mcr p15,0,%0,c15,c12,1"::"r"(v):"memory");}
static void set_event0(uint32_t v){__asm__ volatile("mcr p15,0,%0,c15,c12,2"::"r"(v):"memory");}
static void set_event1(uint32_t v){__asm__ volatile("mcr p15,0,%0,c15,c12,3"::"r"(v):"memory");}
static bool restore(void){
    control(0);ln_arm1176_barrier();
    observation[3]=pmnc();uint32_t current=observation[3]&PMNC_KNOWN;
    if(current&~0x700u)return false;
    if(current&0x700u){
        /* These flags were created by this operation: baseline admission
         * required every inherited flag to be clear. Clear with E already
         * high, as required by the ARM1176 interrupt-clear semantics. */
        set_cycles(0);set_event0(0);set_event1(0);
        control(1);ln_arm1176_barrier();control(0x701u);control(0);ln_arm1176_barrier();
        if(pmnc()&PMNC_KNOWN)return false;
    }
    set_cycles(observation[4]);set_event0(observation[5]);set_event1(observation[6]);
    ln_arm1176_barrier();
    observation[3]=pmnc();observation[7]=cycles();observation[8]=event0();observation[9]=event1();
    observation[13]=(!(observation[3]&PMNC_KNOWN)?1u:0u)|
        (observation[4]==observation[7]?2u:0u)|(observation[5]==observation[8]?4u:0u)|
        (observation[6]==observation[9]?8u:0u);
    return observation[13]==15u;
}
enum ln_arm1176_measure_result ln_arm1176_measure_clock(uint32_t (*time_us)(void),uint32_t *khz){
    for(unsigned n=0;n<14;n++)observation[n]=0;
    if(khz)*khz=0;
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    observation[1]=64;
    if(!time_us||!khz||(flags&0xffu)!=0xd3u||!ln_arm1176_physical_entry_ready())return LN_ARM1176_MEASURE_UNAVAILABLE;
    observation[2]=pmnc();
    if(observation[2]&PMNC_KNOWN){observation[1]=65;return LN_ARM1176_MEASURE_UNAVAILABLE;}
    observation[4]=cycles();observation[5]=event0();observation[6]=event1();
    if(pmnc()&PMNC_KNOWN){observation[1]=65;return LN_ARM1176_MEASURE_UNAVAILABLE;}
    set_cycles(0);set_event0(0);set_event1(0);ln_arm1176_barrier();
    uint32_t error=66;
    if(cycles()||event0()||event1())goto cleanup;
    control(1);ln_arm1176_barrier();
    error=67;if((pmnc()&PMNC_KNOWN)!=1u)goto cleanup;
    uint32_t start=time_us(),first=cycles(),elapsed=0,budget=1000000u;
    do{elapsed=time_us()-start;}while(elapsed<25000u&&--budget);
    observation[10]=elapsed;observation[11]=cycles()-first;
    error=68;if(!budget||elapsed<20000u||elapsed>50000u)goto cleanup;
    uint32_t whole=observation[11]/elapsed,remainder=observation[11]%elapsed;
    error=69;if(whole>1000u)goto cleanup;
    uint32_t rate=whole*1000u+remainder*1000u/elapsed;
    if(rate<1000u||rate>1000000u)goto cleanup;
    observation[12]=rate;error=0;
cleanup:
    observation[1]=error;
    if(!restore()){
        observation[0]=LN_ARM1176_MEASURE_RESTORE_FAILED;
        return LN_ARM1176_MEASURE_RESTORE_FAILED;
    }
    if(error){observation[0]=LN_ARM1176_MEASURE_FAILED;return LN_ARM1176_MEASURE_FAILED;}
    *khz=observation[12];observation[0]=LN_ARM1176_MEASURED;return LN_ARM1176_MEASURED;
}
void ln_arm1176_performance_diagnostics(uint32_t out[14]){
    if(out)for(unsigned n=0;n<14;n++)out[n]=observation[n];
}
