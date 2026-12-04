/* Native Timer A watchdog lease. The Nano's CON40/PRE239 clock measured
 * 5,000 ticks in 100,006 us; Classic's PRE119 timing is not used. */
#include "watchdog.h"
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define A(o) REG(0x3c700000u+(o))
#define APB (1u<<5)
#define SOURCE 1u
static struct ln_s5l8720_watchdog_status state;
static struct {uint32_t gate1,gate4,control,prescale,data0,data1;} before;
static uint32_t mask(void){
    uint32_t old,masked;
    __asm__ volatile("mrs %0,cpsr\norr %1,%0,#0xc0\nmsr cpsr_c,%1"
                     :"=&r"(old),"=&r"(masked)::"memory");return old;
}
static bool accessible(void){return !(REG(0x3c50004cu)&APB)&&!(REG(0x3c50006cu)&SOURCE);}
static bool stop(void){
    A(4)=0;A(0)=0x70040;ln_arm1176_barrier();state.armed=0;
    return !(A(4)&1u)&&!(A(0)&0x70000u);
}
bool ln_s5l8720_watchdog_active(void){return state.owned;}
bool ln_s5l8720_watchdog_pending(void){return state.owned&&accessible()&&(A(0)&0x10000u);}
bool ln_s5l8720_watchdog_stop(void){
    if(!state.owned)return true;
    if(!accessible()){state.error=68;return false;}
    uint32_t flags=mask();bool ok=stop();if(!ok)state.error=69;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_watchdog_close(void){
    if(!state.owned)return true;
    uint32_t flags=mask();
    REG(0x3c50004cu)&=~APB;REG(0x3c50006cu)&=~SOURCE;ln_arm1176_barrier();
    bool ok=stop();A(0x10)=before.prescale;A(8)=before.data0;A(12)=before.data1;
    A(4)=2;ln_arm1176_barrier();A(4)=0;A(0)=before.control;ln_arm1176_barrier();
    ok=ok&&A(0)==before.control&&A(4)==0&&A(0x10)==before.prescale&&
        A(8)==before.data0&&A(12)==before.data1&&A(0x14)==0;
    if(ok){
        REG(0x3c50006cu)=(REG(0x3c50006cu)&~SOURCE)|(before.gate4&SOURCE);
        REG(0x3c50004cu)=(REG(0x3c50004cu)&~APB)|(before.gate1&APB);ln_arm1176_barrier();
        ok=((REG(0x3c50006cu)^before.gate4)&SOURCE)==0&&((REG(0x3c50004cu)^before.gate1)&APB)==0;
    }
    if(ok){state.owned=0;state.error=0;}else state.error=70;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_watchdog_init(void){
    if(state.owned)return false;
    state=(struct ln_s5l8720_watchdog_status){.error=64};
    if(!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init())return false;
    uint32_t flags=mask();before.gate1=REG(0x3c50004cu);before.gate4=REG(0x3c50006cu);
    if(!(before.gate1&APB)||!(before.gate4&SOURCE)||
       (REG(0x38e00010u)&(1u<<LN_S5L8720_WATCHDOG_IRQ))){
        state.error=65;ln_arm1176_irq_restore(flags);return false;
    }
    REG(0x3c50004cu)&=~APB;REG(0x3c50006cu)&=~SOURCE;ln_arm1176_barrier();
    before.control=A(0);before.prescale=A(0x10);before.data0=A(8);before.data1=A(12);
    state.prior_counter=A(0x14);
    state.control=before.control;state.command=A(4);state.count=state.prior_counter;
    if(state.command||(before.control&0x70000u)){
        REG(0x3c50006cu)=(REG(0x3c50006cu)&~SOURCE)|(before.gate4&SOURCE);
        REG(0x3c50004cu)=(REG(0x3c50004cu)&~APB)|(before.gate1&APB);ln_arm1176_barrier();
        state.error=66;ln_arm1176_irq_restore(flags);return false;
    }
    state.owned=1;A(4)=0;A(0)=0x70040;A(0x10)=239;A(8)=65535;A(12)=65535;
    A(4)=2;ln_arm1176_barrier();A(4)=0;
    bool ok=A(0)==0x40&&A(0x10)==239&&A(0x14)==0;
    if(ok)state.error=0;else{(void)ln_s5l8720_watchdog_close();state.error=67;}
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_watchdog_arm(uint32_t milliseconds){
    if(!state.owned||!accessible()||milliseconds<10||milliseconds>1000)return false;
    uint32_t flags=mask();bool ok=stop();
    if(ok){
        A(0x10)=239;A(8)=milliseconds*50u;A(12)=65535;A(4)=2;ln_arm1176_barrier();
        ok=A(0x14)==0&&A(8)==milliseconds*50u;
    }
    if(ok){
        A(0)=0x71040;state.period_us=milliseconds*1000u;
        state.started_us=ln_s5l8720_time_us();state.armed=1;state.error=0;
        A(4)=1;ln_arm1176_barrier();
    }else state.error=71;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_watchdog_feed(void){
    if(!state.owned||!state.armed||!accessible())return false;
    uint32_t flags=mask(),now=ln_s5l8720_time_us();
    bool ok=!ln_s5l8720_watchdog_pending()&&now-state.started_us<state.period_us;
    if(ok){A(4)=3;ln_arm1176_barrier();state.started_us=now;}
    else state.error=72;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_watchdog_take(void){
    if(!state.armed||!ln_s5l8720_watchdog_pending())return false;
    uint32_t elapsed=ln_s5l8720_time_us()-state.started_us;
    if(!ln_s5l8720_watchdog_stop())return false;
    state.events++;state.last_elapsed_us=elapsed;return true;
}
void ln_s5l8720_watchdog_snapshot(struct ln_s5l8720_watchdog_status *out){
    if(!out)return;
    uint32_t flags=mask();
    if(state.owned&&accessible()){state.control=A(0);state.command=A(4);state.count=A(0x14);}
    *out=state;ln_arm1176_irq_restore(flags);
}
