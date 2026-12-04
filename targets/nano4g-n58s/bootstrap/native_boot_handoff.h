#ifndef LINNET_N58_NATIVE_BOOT_HANDOFF_H
#define LINNET_N58_NATIVE_BOOT_HANDOFF_H
#include <stdbool.h>
#include <stdint.h>
#define LN_N58_NATIVE_BOOT_HANDOFF_BYTES 512u
/* The installed Linnet updater and its Recovery accept User and Developer OS
 * slots. Other compiled roles retain their existing User-only policy. */
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) || defined(LINNET_N58_RECOVERY_LINK_CANDIDATE)
#define LN_N58_NATIVE_OS_PROFILES 3u
#else
#define LN_N58_NATIVE_OS_PROFILES 1u
#endif
struct ln_n58_native_boot_handoff {
    uint64_t root_generation;
    uint32_t slot,boot_generation,image_bytes,source_bytes,source_crc;
    uint8_t installation_id[32],root_sha256[32],image_sha256[32],source_sha256[32];
    uint8_t image_header[128];
};
/* CPU-only RAM handoff grammar. Header CRC/target/profile/address bounds and
 * identities are checked here; caller separately proves full executing-image
 * SHA, actual SRAM source and fresh physical Root/INS2/mapping. Neither decoding
 * nor the CRC supplies NAND admission, Boot health, entry or installation.
 * Complete output is unchanged on refusal; wire/state must be disjoint. */
bool ln_n58_native_boot_handoff_encode(const struct ln_n58_native_boot_handoff *,uint8_t out[512]);
bool ln_n58_native_boot_handoff_decode(const uint8_t wire[512],struct ln_n58_native_boot_handoff *);
/* One exact native Root-aware OS ABI descriptor, bound to its LNOS build.
 * Container/SHA validation and actual image execution remain separate. */
bool ln_n58_native_boot_image_capable(const uint8_t *image,unsigned bytes);
bool ln_n58_native_boot_image_capable_progress(const uint8_t *image,unsigned bytes,
    void (*progress)(void *),void *context);
#endif
