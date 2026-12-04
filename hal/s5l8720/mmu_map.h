#ifndef LINNET_S5L8720_MMU_MAP_H
#define LINNET_S5L8720_MMU_MAP_H
#include <stdbool.h>
#include <stdint.h>
/* ARMv6 identity sections, domain0 privileged R/W. Resident CPU memory is
 * write-back; SDRAM outside the resident image and the SRAM handoff are
 * noncacheable. Peripheral sections are strongly ordered and execute-never.
 * Unmapped addresses fault instead of receiving an unrestricted identity map. */
bool ln_n58_mmu_table_build(uint32_t table[4096]);
/* Only the NAND/USB/audio reservations are current DMA destinations. Uncached page
 * tables, return records and unassigned memory do not grant DMA authority. */
bool ln_n58_mmu_dma_range(uintptr_t start,uint32_t bytes);
#endif
