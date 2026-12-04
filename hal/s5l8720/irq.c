/* Linnet native S5L8720 interrupt ownership, with two 32-source PL192s.
 * Register and non-vectored status-dispatch facts: ARM DDI 0273A section 3.3,
 * https://documentation-service.arm.com/static/5e8e218b88295d1e18d37489
 * N58 controller bases are recorded in its pinned hardware reference.
 * Software dispatch reads both IRQSTATUS registers. It never reads ADDRESS,
 * so it does not push a vectored-priority stack or emit fictitious EOIs. */
#include "irq.h"
#include "hal/arm1176/state.h"
#include "memory_layout.h"
#include "timer.h"
#define VIC(bank,offset) (*(volatile uint32_t *)(uintptr_t)(0x38e00000u+0x1000u*(bank)+(offset)))
extern bool ln_n58_memory_available(void);
static struct ln_s5l8720_irq_status state;
static struct {ln_s5l8720_irq_handler handler;void *context;} sources[64];
static uint32_t identity(unsigned bank,unsigned offset){
    uint32_t value=0;
    for(unsigned n=0;n<4;n++)value|=(VIC(bank,offset+4u*n)&255u)<<(8u*n);
    return value;
}
bool ln_s5l8720_irq_identify(void){
    if(!ln_arm1176_runtime_ready()||!ln_n58_memory_available())return false;
    bool known=true;
    for(unsigned bank=0;bank<2;bank++){
        state.peripheral_id[bank]=identity(bank,0xfe0);
        state.cell_id[bank]=identity(bank,0xff0);
        state.enabled[bank]=VIC(bank,0x10);state.last_pending[bank]=VIC(bank,0);
        if((state.peripheral_id[bank]&0xff0fffffu)!=0x00041192u||
           state.cell_id[bank]!=0xb105f00du)known=false;
    }
    return known;
}
bool ln_s5l8720_irq_init(const void *native_vectors){
    if(state.initialized)return false;
    state=(struct ln_s5l8720_irq_status){.error=64};
    uintptr_t vectors=(uintptr_t)native_vectors;
    struct ln_arm1176_state cpu;uint32_t flags;
    __asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if(vectors<LN_N58_RAM_START||vectors>=LN_N58_ECC_START||(vectors&31u)||
       (flags&0x3fu)!=0x13u||(flags&0xc0u)!=0xc0u||
       !ln_arm1176_snapshot(&cpu)||!ln_arm1176_runtime_ready()||
       cpu.vectors!=vectors||(cpu.control&0x01002000u)||!ln_n58_memory_available()||
       !ln_s5l8720_time_init())return false;
    state.error=65;
    if(!ln_s5l8720_irq_identify())return false;
    for(unsigned n=0;n<64;n++)sources[n]=(__typeof__(sources[0])){0};
    /* Native entry has transferred ownership of every interrupt source.
     * Clear software assertions, route all sources to IRQ, and keep them
     * disabled until their actual device driver registers a callback. */
    state.error=66;
    for(unsigned bank=0;bank<2;bank++){
        VIC(bank,0x14)=UINT32_MAX;VIC(bank,0x1c)=UINT32_MAX;
        VIC(bank,0x0c)=0;VIC(bank,0x24)=0xffffu;
        ln_arm1176_barrier();
        if(VIC(bank,0x10)||VIC(bank,0x18)||VIC(bank,0x0c)||
           (VIC(bank,0x24)&0xffffu)!=0xffffu)return false;
    }
    state.initialized=1;state.error=0;return true;
}
bool ln_s5l8720_irq_register(unsigned source,ln_s5l8720_irq_handler handler,void *context){
    if(!state.initialized||source>=64)return false;
    uintptr_t address=(uintptr_t)handler;
    if(handler&&(address<LN_N58_RAM_START||address>=LN_N58_ECC_START||(address&3u)))return false;
    uint32_t flags=ln_arm1176_irq_save();
    VIC(source>>5,0x14)=1u<<(source&31u);
    VIC(source>>5,0x1c)=1u<<(source&31u);
    sources[source].context=context;sources[source].handler=handler;
    ln_arm1176_barrier();ln_arm1176_irq_restore(flags);return true;
}
bool ln_s5l8720_irq_shutdown(void){
    if(!state.initialized)return true;
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u||(flags&0xc0u)!=0xc0u)return false;
    for(unsigned bank=0;bank<2;bank++){
        VIC(bank,0x14)=UINT32_MAX;VIC(bank,0x1c)=UINT32_MAX;
    }
    ln_arm1176_barrier();
    for(unsigned bank=0;bank<2;bank++)if(VIC(bank,0x10)||VIC(bank,0x18))return false;
    for(unsigned n=0;n<64;n++)sources[n]=(__typeof__(sources[0])){0};
    state.initialized=0;state.enabled[0]=state.enabled[1]=0;return true;
}
bool ln_s5l8720_irq_enable(unsigned source,bool enabled){
    if(!state.initialized||source>=64)return false;
    uint32_t flags=ln_arm1176_irq_save();
    if(enabled&&!sources[source].handler){ln_arm1176_irq_restore(flags);return false;}
    uint32_t mask=1u<<(source&31u);
    VIC(source>>5,enabled?0x10:0x14)=mask;ln_arm1176_barrier();
    bool ok=!!(VIC(source>>5,0x10)&mask)==enabled;
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_irq_software(unsigned source,bool asserted){
    if(!state.initialized||source>=64)return false;
    uint32_t flags=ln_arm1176_irq_save();
    if(asserted&&!sources[source].handler){ln_arm1176_irq_restore(flags);return false;}
    VIC(source>>5,asserted?0x18:0x1c)=1u<<(source&31u);
    ln_arm1176_barrier();ln_arm1176_irq_restore(flags);return true;
}
void ln_s5l8720_irq_dispatch(void){
    if(!state.initialized)return;
    uint32_t began=ln_s5l8720_time_us();state.entries++;
    uint32_t pending[2]={VIC(0,0),VIC(1,0)};
    state.last_pending[0]=pending[0];state.last_pending[1]=pending[1];
    if(!(pending[0]|pending[1]))state.spurious++;
    for(unsigned bank=0;bank<2;bank++)for(unsigned bit=0;bit<32;bit++){
        uint32_t mask=1u<<bit;if(!(pending[bank]&mask))continue;
        unsigned source=32u*bank+bit;
        ln_s5l8720_irq_handler handler=sources[source].handler;
        if(handler&&handler(sources[source].context))state.handled++;
        else{VIC(bank,0x14)=mask;state.unhandled++;}
    }
    ln_arm1176_barrier();
    uint32_t elapsed=ln_s5l8720_time_us()-began;
    if(elapsed>state.max_us)state.max_us=elapsed;
}
void ln_s5l8720_irq_snapshot(struct ln_s5l8720_irq_status *out){
    if(!out)return;
    uint32_t flags=ln_arm1176_irq_save();
    if(state.initialized)for(unsigned bank=0;bank<2;bank++)state.enabled[bank]=VIC(bank,0x10);
    *out=state;ln_arm1176_irq_restore(flags);
}
