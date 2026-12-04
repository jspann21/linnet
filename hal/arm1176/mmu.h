#ifndef LINNET_ARM1176_MMU_H
#define LINNET_ARM1176_MMU_H
#include <stdbool.h>
#include <stdint.h>
/* An incoming image never inherits this policy. The caller provides a complete
 * uncached, 16K-aligned first-level identity table with an admitted CPU/DMA
 * layout. Enable starts from physical cache-off state; disable restores the
 * exact saved CP15 controls with interrupts masked across cache cleaning. */
bool ln_arm1176_mmu_enable(const uint32_t table[4096]);
bool ln_arm1176_mmu_owned(void);
bool ln_arm1176_mmu_ready(void);
bool ln_arm1176_mmu_disable(void);
bool ln_arm1176_mmu_clean(void);
bool ln_arm1176_mmu_clean_range(const void *address,uint32_t bytes);
void ln_arm1176_mmu_diagnostics(uint32_t out[14]);
#endif
