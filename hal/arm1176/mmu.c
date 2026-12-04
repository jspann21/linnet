/* Original ARM1176 ownership and transition mechanics. ARM DDI0301H:
 * 3.2.13..16 TTBR/TTBCR/DACR, 3.2.22 whole-cache operations,
 * 6.4 enable/disable. Data cache and MMU are always disabled together.
 * There are no virtual cache aliases and no inferred inherited ownership. */
#include "mmu.h"
#include "state.h"
static bool owned;
static uint32_t baseline,original_ttbr,original_control,original_domain,table_address,table_crc;
static void registers(uint32_t *ttbr,uint32_t *control,uint32_t *domain){
    __asm__ volatile("mrc p15,0,%0,c2,c0,0\nmrc p15,0,%1,c2,c0,2\nmrc p15,0,%2,c3,c0,0"
        :"=r"(*ttbr),"=r"(*control),"=r"(*domain));
}
static uint32_t digest(const uint32_t *table){
    uint32_t crc=UINT32_MAX;
    const uint8_t *bytes=(const uint8_t *)table;
    for(unsigned n=0;n<16384;n++){
        crc^=bytes[n];for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);
    }
    return ~crc;
}
bool ln_arm1176_mmu_owned(void){return owned;}
bool ln_arm1176_mmu_ready(void){
    if(!owned)return false;
    struct ln_arm1176_state state;uint32_t ttbr,control,domain;
    if(!ln_arm1176_snapshot(&state)||state.control!=(baseline|0x00801005u))return false;
    registers(&ttbr,&control,&domain);
    return ttbr==table_address&&!control&&domain==1;
}
bool ln_arm1176_mmu_enable(const uint32_t table[4096]){
    uintptr_t address=(uintptr_t)table;
    if(!table||(address&0x3fffu)||address>UINT32_MAX-16383u)return false;
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u)return false;
    ln_arm1176_irq_restore(flags|0xc0u);
    bool ok=false;struct ln_arm1176_state state;
    if(owned){ok=table_address==address&&ln_arm1176_mmu_ready();goto done;}
    if(!ln_arm1176_physical_entry_ready()||!ln_arm1176_snapshot(&state))goto done;
    /* TRE, endian, ForceAP and exception endian are not part of this policy.
     * XP is explicitly enabled and later restored, rather than inherited. */
    if(state.control&0x32000080u)goto done;
    baseline=state.control;table_address=(uint32_t)address;table_crc=digest(table);
    registers(&original_ttbr,&original_control,&original_domain);
    owned=true;
    uint32_t zero=0,domain=1,enabled=baseline|0x00801005u;
    __asm__ volatile("mcr p15,0,%0,c7,c10,4\n"
                     "mcr p15,0,%0,c7,c6,0\n"
                     "mcr p15,0,%0,c7,c5,0\n"
                     "mcr p15,0,%0,c8,c7,0\n"
                     "mcr p15,0,%0,c2,c0,2\n"
                     "mcr p15,0,%1,c2,c0,0\n"
                     "mcr p15,0,%2,c3,c0,0\n"
                     "mcr p15,0,%0,c7,c10,4\n"
                     "mcr p15,0,%3,c1,c0,0\n"
                     "mcr p15,0,%0,c7,c5,4"
                     ::"r"(zero),"r"(table_address),"r"(domain),"r"(enabled):"memory");
    ok=ln_arm1176_mmu_ready();
    /* Failed admission retains ownership. Neither a partial CP15 write nor
     * an unexpected control readback can claim a safe physical return. */
done:
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_arm1176_mmu_disable(void){
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u)return false;
    ln_arm1176_irq_restore(flags|0xc0u);
    bool ok=false;
    if(!owned){ok=ln_arm1176_physical_entry_ready();goto done;}
    if(!ln_arm1176_mmu_ready())goto done;
    extern void ln_arm1176_mmu_disable_transition(uint32_t,uint32_t,uint32_t,uint32_t);
    ln_arm1176_mmu_disable_transition(baseline,original_ttbr,original_control,original_domain);
    struct ln_arm1176_state state;uint32_t ttbr,control,domain;registers(&ttbr,&control,&domain);
    if(ln_arm1176_snapshot(&state)&&state.control==baseline&&ttbr==original_ttbr&&
       control==original_control&&domain==original_domain){
        owned=false;ok=ln_arm1176_physical_entry_ready();
    }
done:
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_arm1176_mmu_clean(void){
    uint32_t flags;__asm__ volatile("mrs %0,cpsr":"=r"(flags));
    if((flags&0x3fu)!=0x13u||!ln_arm1176_mmu_ready())return false;
    ln_arm1176_irq_restore(flags|0xc0u);
    uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c10,0\nmcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
    ln_arm1176_irq_restore(flags);return true;
}
bool ln_arm1176_mmu_clean_range(const void *address,uint32_t bytes){
    uintptr_t start=(uintptr_t)address;
    if(!address||!bytes||bytes-1u>UINT32_MAX-start||!ln_arm1176_mmu_ready())return false;
    uint32_t last=((uint32_t)start+bytes-1u)&~31u,line=(uint32_t)start&~31u;
    for(;;){
        __asm__ volatile("mcr p15,0,%0,c7,c10,1"::"r"(line):"memory");
        if(line==last)break;line+=32u;
    }
    ln_arm1176_barrier();return true;
}
void ln_arm1176_mmu_diagnostics(uint32_t out[14]){
    if(!out)return;
    uint32_t ttbr,control,domain;registers(&ttbr,&control,&domain);
    struct ln_arm1176_state state;bool cpu=ln_arm1176_snapshot(&state);
    const uint32_t v[]={owned,ln_arm1176_mmu_ready(),cpu?state.control:0,baseline,
        ttbr,control,domain,table_crc,table_address,16384,original_ttbr,original_control,original_domain,
        owned&&table_address?digest((const uint32_t *)(uintptr_t)table_address):0};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
