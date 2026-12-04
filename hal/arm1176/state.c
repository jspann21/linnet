/* ARM1176JZF-S CP15 encodings: ARM DDI 0301H sections 3.2 and 6.4.3.
 * With M/C/TRE clear, the owned I bit enables instruction caching while data
 * remains strongly ordered. No page tables, data-cache aliases or cached DMA.
 * Incoming images still require every cache and the MMU disabled. */
#include "state.h"
#ifndef LINNET_ARM1176_PHYSICAL_ONLY
#include "mmu.h"
#endif
static bool instruction_owned;
static uint32_t instruction_baseline;
bool ln_arm1176_snapshot(struct ln_arm1176_state *out){
    if(!out)return false;
    __asm__ volatile("mrc p15,0,%0,c0,c0,0":"=r"(out->cpu));
    if((out->cpu&0xff0ffff0u)!=0x410fb760u)return false;
    __asm__ volatile("mrc p15,0,%0,c0,c0,1":"=r"(out->cache_type));
    __asm__ volatile("mrc p15,0,%0,c1,c0,0":"=r"(out->control));
    __asm__ volatile("mrc p15,0,%0,c12,c0,0":"=r"(out->vectors));
    return true;
}
bool ln_arm1176_physical_entry_ready(void){
    struct ln_arm1176_state state;
    return ln_arm1176_snapshot(&state)&&!(state.control&0x10001085u);
}
bool ln_arm1176_data_uncached_ready(void){
    struct ln_arm1176_state state;
    if(!ln_arm1176_snapshot(&state)||(state.control&0x10000085u))return false;
    return instruction_owned?state.control==(instruction_baseline|0x1000u):!(state.control&0x1000u);
}
bool ln_arm1176_runtime_ready(void){
#ifdef LINNET_ARM1176_PHYSICAL_ONLY
    return ln_arm1176_data_uncached_ready();
#else
    return ln_arm1176_mmu_owned()?ln_arm1176_mmu_ready():ln_arm1176_data_uncached_ready();
#endif
}
static void instruction_invalidate(void){
    uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c10,4\n"
                     "mcr p15,0,%0,c7,c5,0\n"
                     "mcr p15,0,%0,c7,c5,6\n"
                     "mcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
}
static void instruction_control(uint32_t value){
    uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c10,4\n"
                     "mcr p15,0,%1,c1,c0,0\n"
                     "mcr p15,0,%0,c7,c5,4"::"r"(zero),"r"(value):"memory");
}
bool ln_arm1176_instruction_cache_enable(void){
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u)return false;
    ln_arm1176_irq_restore(flags|0xc0u);
    bool ok=false;struct ln_arm1176_state state;
    if(instruction_owned){ok=ln_arm1176_data_uncached_ready();goto done;}
    if(!ln_arm1176_physical_entry_ready()||!ln_arm1176_snapshot(&state))goto done;
    instruction_baseline=state.control;
    instruction_invalidate();instruction_control(instruction_baseline|0x1000u);
    instruction_owned=true;
    ok=ln_arm1176_data_uncached_ready();
    /* On an unexpected readback retain ownership. Do not claim that an
     * unverified control write restored the physical entry envelope. */
done:
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_arm1176_instruction_cache_disable(void){
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u)return false;
    ln_arm1176_irq_restore(flags|0xc0u);
    bool ok=false;struct ln_arm1176_state state;
    if(!instruction_owned){ok=ln_arm1176_physical_entry_ready();goto done;}
    if(!ln_arm1176_data_uncached_ready())goto done;
    instruction_control(instruction_baseline);instruction_invalidate();
    if(ln_arm1176_snapshot(&state)&&state.control==instruction_baseline){
        instruction_owned=false;ok=ln_arm1176_physical_entry_ready();
    }
done:
    ln_arm1176_irq_restore(flags);return ok;
}
uint32_t ln_arm1176_irq_save(void){
    uint32_t flags,masked;
    __asm__ volatile("mrs %0,cpsr\norr %1,%0,#0x80\nmsr cpsr_c,%1"
                     :"=&r"(flags),"=&r"(masked)::"memory");
    return flags;
}
void ln_arm1176_irq_restore(uint32_t flags){
    __asm__ volatile("msr cpsr_c,%0"::"r"(flags):"memory");
}
void ln_arm1176_barrier(void){
    uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
}
bool ln_arm1176_wait_for_interrupt(void){
    uint32_t flags,zero=0;
    __asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u||!(flags&0x80u)||!ln_arm1176_runtime_ready())return false;
    /* Drain writes that enable the wake source before entering standby.
     * Keep IRQ masked across the caller's final work check and this WFI;
     * unmasking before WFI can consume the only wake in that gap. */
    __asm__ volatile("mcr p15,0,%0,c7,c10,4\n"
                     "mcr p15,0,%0,c7,c0,4"::"r"(zero):"memory");
    return true;
}
bool ln_arm1176_code_publish(const void *address,uint32_t bytes){
    uintptr_t start=(uintptr_t)address;
    if(!address||!bytes||bytes-1u>UINT32_MAX-start||!ln_arm1176_runtime_ready())return false;
#ifndef LINNET_ARM1176_PHYSICAL_ONLY
    if(ln_arm1176_mmu_owned()&&!ln_arm1176_mmu_clean_range(address,bytes))return false;
#endif
    instruction_invalidate();
    return true;
}
bool ln_arm1176_physical_code_publish(const void *address,uint32_t bytes){
    uintptr_t start=(uintptr_t)address;
    if(!address||!bytes||bytes-1u>UINT32_MAX-start||!ln_arm1176_physical_entry_ready())return false;
    instruction_invalidate();return true;
}
