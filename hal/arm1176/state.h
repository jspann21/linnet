#ifndef LINNET_ARM1176_STATE_H
#define LINNET_ARM1176_STATE_H
#include <stdbool.h>
#include <stdint.h>
struct ln_arm1176_state {uint32_t cpu,cache_type,control,vectors;};
bool ln_arm1176_snapshot(struct ln_arm1176_state *out);
/* Qualified initial physical-address envelope; no ARM926 aliases or cache
 * state are accepted implicitly. Full cached DMA needs separate admission. */
bool ln_arm1176_physical_entry_ready(void);
/* Runtime may enable only its own instruction cache. M/C/TRE remain clear,
 * so all DMA data stays strongly ordered with physical addresses. Never use
 * this less restrictive runtime check for incoming-image admission. */
bool ln_arm1176_data_uncached_ready(void);
/* Runtime admission for either the owned physical I-cache profile or an
 * explicitly owned MMU policy. Never use for incoming-image admission. */
bool ln_arm1176_runtime_ready(void);
bool ln_arm1176_instruction_cache_enable(void);
bool ln_arm1176_instruction_cache_disable(void);
uint32_t ln_arm1176_irq_save(void);
void ln_arm1176_irq_restore(uint32_t flags);
void ln_arm1176_barrier(void);
/* SVC/ARM with IRQ masked. The caller must enable an owned wake source in
 * the interrupt controller before waiting, and handle it after return.
 * ARM DDI 0301H: nIRQ wakes WFI even with CPSR.I set. No power gates change. */
bool ln_arm1176_wait_for_interrupt(void);
bool ln_arm1176_code_publish(const void *address,uint32_t bytes);
/* BSS-free publication for an SRAM admission stub before C initialization.
 * Requires caches/MMU/TEX remapping off; never accepts runtime ownership. */
bool ln_arm1176_physical_code_publish(const void *address,uint32_t bytes);
#endif
