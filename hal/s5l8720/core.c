/* Native ARM1176 executive adapter. CPU frequency transitions and cached DMA
 * remain refused until qualified. Request 0 preserves the exact
 * admitted clock profile. Frequency stays unknown unless an explicitly
 * flagged startup measurement completes and restores its counter owner. */
#include "hal/api/core.h"
#include "hal/api/platform.h"
#include "hal/arm1176/state.h"
#include "hal/arm1176/mmu.h"
#ifdef LINNET_N58_CLOCK_MEASURE_CANDIDATE
#include "hal/arm1176/performance.h"
#endif
#include "memory_policy.h"
#include "irq.h"
#include "timer.h"
#include "clock_policy.h"
#include "deadline.h"
#include "watchdog.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "startup_trace.h"
#include "disk_mode.h"
#endif
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
extern const uint8_t ln_start[];
extern bool ln_n58_memory_available(void);
static struct ln_core_status state;
static volatile uint32_t wakes;
static bool initialized,scheduled;
static uint32_t wake_due,clock_failure;
static bool timer_irq(void *context){
    (void)context;
    if(!ln_s5l8720_deadline_take())return false;
    scheduled=false;wakes|=LINNET_WAKE_TIMER;
    /* Polled input must advance while storage keeps the executive busy too,
     * not only after the first idle wait. Keep a 1 ms foreground wake lease. */
    if(!ln_s5l8720_deadline_arm(1000))return false;
    scheduled=true;wake_due=ln_s5l8720_time_us()+1000u;return true;
}
bool ln_core_init(void){
    if(initialized)return true;
    state=(struct ln_core_status){0};wakes=0;scheduled=false;
    if(!ln_arm1176_physical_entry_ready()||!ln_n58_memory_available()||
       !ln_s5l8720_time_init())return false;
#ifdef LINNET_N58_CLOCK_MEASURE_CANDIDATE
    /* Before the IRQ/deadline executive and caches start. Measurement never
     * changes PLLs or dividers; unavailable keeps clock_hz unknown. A failed
     * counter restoration cannot be carried into the running executive. */
    uint32_t khz=0;
    enum ln_arm1176_measure_result measured=ln_arm1176_measure_clock(ln_s5l8720_time_us,&khz);
    if(measured==LN_ARM1176_MEASURE_RESTORE_FAILED)ln_platform_hardware_reset();
    if(measured==LN_ARM1176_MEASURED)state.clock_hz=khz*1000u;
#endif
    if(!ln_n58_clock_policy_init()||!ln_s5l8720_irq_init(ln_start)||
       !ln_s5l8720_deadline_init()||
       !ln_s5l8720_irq_register(7,timer_irq,0)||!ln_s5l8720_irq_enable(7,true)||
       !ln_s5l8720_deadline_arm(1000))return false;
    scheduled=true;wake_due=ln_s5l8720_time_us()+1000u;
    state.timer_valid=state.sdram_valid=1;initialized=true;
    uint32_t flags=ln_arm1176_irq_save();ln_arm1176_irq_restore(flags&~0x80u);
    return true;
}
uint32_t ln_core_irq_save(void){return ln_arm1176_irq_save();}
void ln_core_irq_restore(uint32_t flags){ln_arm1176_irq_restore(flags);}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_disk_resume_timer(uint32_t player_flags){
    /* The exclusive disk owner returns with IRQ masked. Its elapsed time
     * can exceed the old deadline. Install a fresh player tick and retain
     * the resulting wake so the first executive pass polls the click wheel. */
    uint32_t start=ln_s5l8720_time_us();
    wakes&=~LINNET_WAKE_TIMER;
    bool armed=ln_s5l8720_deadline_arm(1000u);
    scheduled=armed;wake_due=start+1000u;
    ln_core_irq_restore(player_flags);
    if(!armed)return false;
    while(!(wakes&LINNET_WAKE_TIMER)){
        if(ln_s5l8720_time_us()-start>=20000u)return false;
    }
    return true;
}
#endif
void ln_core_irq_dispatch(void){
    ln_s5l8720_irq_dispatch();
    struct ln_s5l8720_irq_status irq;ln_s5l8720_irq_snapshot(&irq);
    state.irq_count=irq.entries;state.unexpected_irq=irq.unhandled;state.irq_max_us=irq.max_us;
}
uint32_t ln_core_take_wakes(void){
    uint32_t flags=ln_arm1176_irq_save(),pending=wakes;wakes=0;
    ln_arm1176_irq_restore(flags);return pending;
}
void ln_core_wake_at(uint32_t due){
    if(!initialized)return;
    uint32_t flags=ln_arm1176_irq_save(),now=ln_s5l8720_time_us();
    int32_t delta=(int32_t)(due-now);
    if(delta<=0)wakes|=LINNET_WAKE_TIMER;
    else if(!scheduled||(int32_t)(due-wake_due)<0){
        if(delta>1000000)delta=1000000;
        if(ln_s5l8720_deadline_arm((uint32_t)delta)){scheduled=true;wake_due=now+(uint32_t)delta;}
    }
    ln_arm1176_irq_restore(flags);
}
void ln_core_idle_until(uint32_t due){
    if(!initialized)return;
    uint32_t flags=ln_arm1176_irq_save(),start=ln_s5l8720_time_us();
    int32_t delay=(int32_t)(due-start);
    /* Polled native input and USB retain a 1 ms executive service bound. */
    if(delay>1000)delay=1000;
    if(delay>0&&!wakes){
        ln_core_wake_at(start+(uint32_t)delay);
        if(scheduled&&ln_arm1176_wait_for_interrupt()){
            state.idle_count++;state.idle_us+=ln_s5l8720_time_us()-start;
        }
    }
    ln_arm1176_irq_restore(flags);
    int32_t late=(int32_t)(ln_s5l8720_time_us()-due);
    if(late>0&&(uint32_t)late>state.deadline_late_us)state.deadline_late_us=(uint32_t)late;
}
void ln_core_usb_rearm(void){wakes|=LINNET_WAKE_USB;}
void ln_core_input_rearm(void){wakes|=LINNET_WAKE_INPUT;}
void ln_core_snapshot(struct ln_core_status *out){
    if(!out)return;
    uint32_t flags=ln_arm1176_irq_save();struct ln_arm1176_state cpu;
    if(ln_arm1176_snapshot(&cpu))state.cache_control=cpu.control;
    state.clock_source=REG(0x3c500000u);state.pll_control=REG(0x3c500020u);
    state.wake_sources=wakes;*out=state;ln_arm1176_irq_restore(flags);
}
bool ln_core_clock_set(uint32_t hz){
    bool ok=initialized&&ln_n58_clock_preserve(hz);
    clock_failure=ok?0:ln_n58_clock_policy_error();
    if(!initialized)clock_failure=1;
    return ok;
}
uint32_t ln_core_clock_failure(void){return clock_failure;}
bool ln_core_cop_pause(bool paused){(void)paused;return false;}
bool ln_core_cache_enable(void){
#ifdef LINNET_IMAGE_OS
    return initialized&&ln_n58_memory_policy_enable();
#else
    return initialized&&ln_arm1176_instruction_cache_enable();
#endif
}
bool ln_core_cache_clean(void){
    if(ln_arm1176_mmu_owned())return ln_arm1176_mmu_clean();
    ln_arm1176_barrier();return ln_arm1176_data_uncached_ready();
}
bool ln_core_cache_disable(void){
    return ln_arm1176_mmu_owned()?ln_arm1176_mmu_disable():ln_arm1176_instruction_cache_disable();
}
bool ln_core_code_publish(const void *p,uint32_t bytes){return ln_arm1176_code_publish(p,bytes);}
bool ln_core_delay_us(uint32_t delay){return ln_s5l8720_delay_us(delay);}
void ln_core_watchdog_arm(void){
    if(!initialized&&!ln_core_init())ln_platform_hardware_reset();
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    ln_arm1176_irq_restore(flags|0xc0u);
    if((!ln_s5l8720_watchdog_active()&&!ln_s5l8720_watchdog_init())||
       !ln_s5l8720_watchdog_arm(1000)){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        struct ln_s5l8720_watchdog_status failed;ln_s5l8720_watchdog_snapshot(&failed);
        ln_n58_startup_trace(252,failed.error,REG(0x3c50004cu),REG(0x3c50006cu));
        ln_n58_startup_trace(253,failed.control,failed.command,failed.count);
#endif
        ln_platform_hardware_reset();
    }
    REG(0x38e0000cu)|=1u<<8;REG(0x38e00010u)=1u<<8;ln_arm1176_barrier();
    ln_arm1176_irq_restore(flags&~0x40u);
}
void ln_core_watchdog_feed(void){(void)ln_s5l8720_watchdog_feed();}
void ln_core_watchdog_disarm(void){
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    ln_arm1176_irq_restore(flags|0xc0u);
    REG(0x38e00014u)=1u<<8;REG(0x38e0001cu)=1u<<8;
    if(!ln_s5l8720_watchdog_close())ln_platform_hardware_reset();
    REG(0x38e0000cu)&=~(1u<<8);ln_arm1176_barrier();
}
void ln_core_watchdog_fiq(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    ln_n58_startup_trace(251,REG(0x38e00004u),REG(0x3c700000u),ln_s5l8720_time_us());
#endif
    ln_platform_hardware_reset();
}

#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
void ln_n58_watchdog_fiq_at(uint32_t pc,uint32_t flags){
    extern void ln_n58_recovery_diagnostics(uint32_t out[14]);
    uint32_t diagnostic[14];struct ln_s5l8720_watchdog_status watchdog;
    ln_n58_recovery_diagnostics(diagnostic);ln_s5l8720_watchdog_snapshot(&watchdog);
    ln_n58_startup_trace(255,ln_n58_executive_boundary,diagnostic[0],diagnostic[11]);
    ln_n58_startup_trace(254,pc,flags,ln_s5l8720_time_us()-watchdog.started_us);
    ln_platform_hardware_reset();
}
#endif
