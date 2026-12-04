/* Original ARM1176 translation policy. Descriptor/attribute facts: ARM
 * DDI0301H sections6.6.2 and6.11.2; XP=1, TRE=0. This table alone neither
 * enables the MMU nor establishes ownership of inherited cache state. */
#include "mmu_map.h"
#include "memory_layout.h"
#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_STANDALONE_CANDIDATE) && \
    defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)
#include "linnet_target.h"
_Static_assert((LINNET_LOADER_SNAPSHOT&0xfffffu)==0&&LINNET_LOADER_CAPACITY==0x100000u,
    "Standalone Recovery CPU owner requires its separate one-MiB section");
#endif
_Static_assert((LN_N58_RAM_START&0xfffff)==0&&(LN_N58_RAM_END&0xfffff)==0,
    "N58 section policy requires aligned SDRAM");
_Static_assert(LN_N58_ECC_START==LN_N58_RAM_START+0x400000,"Resident section bound changed");
bool ln_n58_mmu_table_build(uint32_t table[4096]){
    if(!table)return false;
    for(unsigned n=0;n<4096;n++)table[n]=0;
    /* AP=01: privileged R/W, user no access. Global, domain0, secure-world
     * identity addresses; the current world's banked MMU owns the table. */
    for(uint32_t address=LN_N58_RAM_START;address<LN_N58_RAM_END;address+=0x100000u){
        uint32_t attributes=address<LN_N58_ECC_START?0x40eu:0x1412u;
        if(address>=LN_N58_CODEC_START&&address<LN_N58_CODEC_START+LN_N58_CODEC_BYTES)
            attributes=0x41eu; /* CPU-only normal cached data, execute-never. */
#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_STANDALONE_CANDIDATE) && \
    defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)
        /* This reservation contains only the complete Recovery CPU owner,
         * including copied readback and publication scratch. NAND callbacks
         * DMA through volume.data/raw before copying into it. Keep its fixed
         * address and lifetime; this mapping adds no DMA allocation. */
        if(address==LINNET_LOADER_SNAPSHOT)attributes=0x41eu;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(address>=LN_N58_PLAYER_START&&address<LN_N58_PLAYER_START+LN_N58_PLAYER_BYTES)
            attributes=0x41eu;
#endif
        /* The table's separate section is privileged read-only after MMU
         * enable. DMA allocation excludes it independently of permissions. */
        if(address==(LN_N58_MMU_START&0xfff00000u))attributes|=0x8000u;
        table[address>>20]=address|attributes;
    }
    /* SRAM includes the authenticated return image and final handoff stub.
     * It must remain executable while the MMU is being disabled. */
    table[LN_N58_HANDOFF_START>>20]=(LN_N58_HANDOFF_START&0xfff00000u)|0x1402u;
    /* All native MMIO owners live in this documented S5L peripheral window.
     * Strongly ordered memory is inherently shareable; no cache aliases. */
    for(uint32_t address=0x38000000u;address<0x3e000000u;address+=0x100000u)
        table[address>>20]=address|0x412u;
    return true;
}
bool ln_n58_mmu_dma_range(uintptr_t start,uint32_t bytes){
    /* Uncached is necessary, not allocation authority. NAND, USB and audio
     * have separate reservations; page tables, the return mailbox, staging,
     * CPU/ECC tables and unassigned SDRAM never grant DMA authority. */
    if(!bytes)return false;
    return (start>=LN_N58_VOLUME_START&&start<LN_N58_VOLUME_START+LN_N58_VOLUME_BYTES&&
            bytes<=LN_N58_VOLUME_START+LN_N58_VOLUME_BYTES-start)||
        (start>=LN_N58_USB_START&&start<LN_N58_USB_START+LN_N58_USB_BYTES&&
            bytes<=LN_N58_USB_START+LN_N58_USB_BYTES-start)||
        (start>=LN_N58_AUDIO_START&&start<LN_N58_AUDIO_START+LN_N58_AUDIO_BYTES&&
            bytes<=LN_N58_AUDIO_START+LN_N58_AUDIO_BYTES-start);
}
