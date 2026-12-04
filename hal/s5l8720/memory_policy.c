/* N58's explicit CPU/DMA map, enabled only after physical entry and the first
 * native frame. Page tables and DMA never reside in cacheable resident BSS. */
#include "memory_policy.h"
#include "memory_layout.h"
#include "mmu_map.h"
#include "hal/arm1176/state.h"
#include "hal/arm1176/mmu.h"
static uint32_t translations[4096] __attribute__((section(".dram.mmu"),aligned(16384)));
bool ln_n58_memory_policy_enable(void){
    if(ln_arm1176_mmu_owned())return ln_arm1176_mmu_ready();
    if((uintptr_t)translations!=LN_N58_MMU_START||!ln_arm1176_data_uncached_ready())return false;
    if(!ln_arm1176_instruction_cache_disable()||!ln_arm1176_physical_entry_ready())return false;
    volatile uint32_t *returned=(volatile uint32_t *)(uintptr_t)(LN_N58_RAM_END-4096u+0x180u);
    for(unsigned n=0;n<16;n++)returned[n]=0;
    if(!ln_n58_mmu_table_build(translations))return false;
    ln_arm1176_barrier();return ln_arm1176_mmu_enable(translations);
}
