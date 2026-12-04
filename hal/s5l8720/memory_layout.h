#ifndef LINNET_S5L8720_MEMORY_LAYOUT_H
#define LINNET_S5L8720_MEMORY_LAYOUT_H
/* N58's admitted 32 MiB physical map. Runtime qualification still owns MIU,
 * retention and clock admission; these reservations do not enable a target. */
#define LN_N58_RAM_START 0x08000000
#define LN_N58_RAM_END 0x0a000000
#define LN_N58_ECC_START 0x08400000
#define LN_N58_ECC_BYTES 0x00010000
#define LN_N58_VOLUME_START 0x08410000
#define LN_N58_VOLUME_BYTES 0x00020000
#define LN_N58_FILESYSTEM_START 0x08430000
#define LN_N58_FILESYSTEM_BYTES 0x00010000
#define LN_N58_AUDIO_START 0x08440000
#define LN_N58_AUDIO_BYTES 0x00050000
#define LN_N58_USB_START 0x08500000
#define LN_N58_USB_BYTES 0x00010000
#define LN_N58_MMU_START 0x08700000
#define LN_N58_MMU_BYTES 0x00004000
#define LN_N58_DISPLAY_START 0x08600000
#define LN_N58_DISPLAY_BYTES 0x00050000
/* Exclusive OS MSC staging, above the normal firmware upload. */
#define LN_N58_DISK_GROUP_START 0x08c00000
#define LN_N58_DISK_GROUP_BYTES 0x00200000
/* CPU-only codec arenas, disjoint from code, NAND/DMA, Link staging, recovery,
 * framebuffer capture and music titles. Never an uncached DMA allocation. */
#define LN_N58_CODEC_START 0x09500000
#define LN_N58_CODEC_BYTES 0x00300000
/* Player service state, frame caches and artwork. CPU-only, execute-never. */
#define LN_N58_PLAYER_START 0x09800000
#define LN_N58_PLAYER_BYTES 0x00700000
/* Immutable recovery image readback for the Root-aware OS. The extra header
 * fits beside the one-MiB payload without borrowing Link's upload reservation. */
#define LN_N58_RECOVERY_IMAGE_START 0x09200000
#define LN_N58_RECOVERY_IMAGE_BYTES 0x00100080
/* Authenticated Apple prefix cache for secondary boot-block reconstruction.
 * CPU-only, never shared with codec, image staging, DMA or retained state. */
#define LN_N58_ROOT_GC_PREFIX_START 0x09310000
#define LN_N58_ROOT_GC_PREFIX_BYTES 0x00025200
#define LN_N58_HANDOFF_START 0x2202c000
#define LN_N58_HANDOFF_BYTES 0x00000100
/* Standalone development also checks a failed-copy recovery record in SRAM.
 * This slot remains above the bootstrap stack and below SRAM end 22030000. */
#define LN_N58_DEVELOPMENT_HANDOFF_BYTES 0x00000200
#define LN_N58_HANDOFF_STACK 0x2202bff0
#endif
