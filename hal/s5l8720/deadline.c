/* Native deadline ownership. Pinned N58 register facts: Timer F at C0,
 * APB gate 57 (bank1 bit25), source gate 131 (bank4 bit3), IRQ7 and TSTAT
 * bits16..18. Use Timer E's physically measured clock selection (CON=40,
 * PRE=11); do not borrow Classic's direct-ECLK CON=440 frequency assumption.
 * The clock selector is RTIME=0; no PLL, MIU or PMU state is changed. */
#include "deadline.h"
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define TF(o) REG(0x3c7000c0u+(o))
#define TSTAT REG(0x3c700118u)
#define APB_GATE (1u<<25)
#define SOURCE_GATE (1u<<3)
#define F_EVENTS (7u<<16)
static struct ln_s5l8720_deadline_status state;
static struct {uint32_t gate1,gate4,control,command,prescale,data0,data1;} before;
static bool accessible(void){return !(REG(0x3c50004cu)&APB_GATE)&&!(REG(0x3c50006cu)&SOURCE_GATE);}
bool ln_s5l8720_deadline_active(void){return state.owned;}
static bool clear(void){
    TSTAT=F_EVENTS;ln_arm1176_barrier();
    uint32_t began=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<10000u;budget++){
        if(!(TSTAT&F_EVENTS))return true;
        if(ln_s5l8720_time_us()-began>=100u)return false;
    }
    return false;
}
static bool stop(void){
    TF(4)=0;TF(0)=0x40;state.armed=0;
    return clear()&&!(TF(4)&1u);
}
bool ln_s5l8720_deadline_stop(void){
    if(!state.owned)return true;
    if(!accessible()){state.error=68;return false;}
    uint32_t flags=ln_arm1176_irq_save();bool ok=stop();
    if(!ok)state.error=69;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_deadline_close(void){
    if(!state.owned)return true;
    uint32_t flags=ln_arm1176_irq_save();
    REG(0x3c50004cu)&=~APB_GATE;REG(0x3c50006cu)&=~SOURCE_GATE;ln_arm1176_barrier();
    bool ok=stop();
    TF(0x10)=before.prescale;TF(8)=before.data0;TF(12)=before.data1;
    TF(4)=2;ln_arm1176_barrier();TF(4)=0;TF(0)=before.control;
    ok=clear()&&ok;
    ok=ok&&TF(0)==before.control&&!(TF(4)&1u)&&TF(0x10)==before.prescale&&
        TF(8)==before.data0&&TF(12)==before.data1&&TF(0x14)==0;
    if(ok){
        REG(0x3c50006cu)=(REG(0x3c50006cu)&~SOURCE_GATE)|(before.gate4&SOURCE_GATE);
        REG(0x3c50004cu)=(REG(0x3c50004cu)&~APB_GATE)|(before.gate1&APB_GATE);
        ok=((REG(0x3c50006cu)^before.gate4)&SOURCE_GATE)==0&&
           ((REG(0x3c50004cu)^before.gate1)&APB_GATE)==0;
    }
    if(ok){state.owned=0;state.error=0;}else state.error=70;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_deadline_init(void){
    if(state.owned)return false;
    state=(struct ln_s5l8720_deadline_status){.error=64};
    if(!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init())return false;
    before.gate1=REG(0x3c50004cu);before.gate4=REG(0x3c50006cu);
    state.error=65;
    if(!(before.gate1&APB_GATE)||!(before.gate4&SOURCE_GATE))return false;
    uint32_t flags=ln_arm1176_irq_save();
    REG(0x3c50004cu)&=~APB_GATE;REG(0x3c50006cu)&=~SOURCE_GATE;ln_arm1176_barrier();
    before.control=TF(0);before.command=TF(4);before.prescale=TF(0x10);
    before.data0=TF(8);before.data1=TF(12);
    state.control=before.control;state.command=before.command;state.prescale=before.prescale;
    state.compare=before.data0;state.count=TF(0x14);state.pending=TSTAT&F_EVENTS;
    if(before.command||state.count||state.pending||(before.control&0x700000u)){
        REG(0x3c50006cu)=(REG(0x3c50006cu)&~SOURCE_GATE)|(before.gate4&SOURCE_GATE);
        REG(0x3c50004cu)=(REG(0x3c50004cu)&~APB_GATE)|(before.gate1&APB_GATE);
        state.error=66;ln_arm1176_irq_restore(flags);return false;
    }
    state.owned=1;TF(4)=0;TF(0)=0x40;TF(0x10)=11;
    TF(8)=UINT32_MAX;TF(12)=UINT32_MAX;TF(4)=2;
    ln_arm1176_barrier();TF(4)=0;
    bool ok=clear()&&(TF(0)&~0x700000u)==0x40&&TF(0x10)==11&&TF(0x14)==0;
    if(ok)state.error=0;
    else{(void)ln_s5l8720_deadline_close();state.error=67;}
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_deadline_arm(uint32_t microseconds){
    if(!state.owned||!accessible()||!microseconds||microseconds>1000000u||
       !ln_s5l8720_time_init())return false;
    uint32_t flags=ln_arm1176_irq_save();
    bool ok=stop();
    if(ok){
        TF(0x10)=11;TF(8)=microseconds;TF(12)=UINT32_MAX;TF(4)=2;ln_arm1176_barrier();
        ok=TF(0x14)==0&&TF(8)==microseconds&&clear();
    }
    if(ok){
        TF(0)=0x1040;state.requested_us=microseconds;
        state.started_us=ln_s5l8720_time_us();state.armed=1;state.error=0;
        TF(4)=1;ln_arm1176_barrier();
    }else state.error=71;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_deadline_pending(void){
    return state.owned&&accessible()&&(TSTAT&(1u<<16));
}
bool ln_s5l8720_deadline_take(void){
    if(!state.armed||!ln_s5l8720_deadline_pending())return false;
    uint32_t elapsed=ln_s5l8720_time_us()-state.started_us;
    if(!ln_s5l8720_deadline_stop())return false;
    state.events++;state.last_elapsed_us=elapsed;return true;
}
void ln_s5l8720_deadline_snapshot(struct ln_s5l8720_deadline_status *out){
    if(!out)return;
    if(state.owned&&accessible()){
        state.control=TF(0);state.command=TF(4);state.prescale=TF(0x10);
        state.compare=TF(8);state.count=TF(0x14);state.pending=TSTAT&F_EVENTS;
    }
    *out=state;
}
