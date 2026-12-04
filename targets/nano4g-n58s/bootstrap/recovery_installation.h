#ifndef LINNET_N58_RECOVERY_INSTALLATION_H
#define LINNET_N58_RECOVERY_INSTALLATION_H
#include "recovery_root.h"
/* Separate private v2 descriptor; v1 binds the compact development runtime and
 * MUST NOT be reinterpreted as immutable recovery R. No v1 migration or native
 * installation is enabled here. Only id/CRC can be patched in a prebuilt v2
 * template. R is fixed for this installation/WAL ABI, outside shared OS A/B.
 * It always starts RECOVERY_ONLY; this descriptor cannot authorize normal OS,
 * Apple, writable storage, a physical region or a recovery-ABI migration. */
struct ln_n58_recovery_installation {
    uint32_t flags,wal_abi,pin_policy,recovery_bytes,entry_address;
    uint8_t id[32],recovery_build[32],recovery_sha256[32],apple_sha256[32];
};
bool ln_n58_recovery_installation_encode(const struct ln_n58_recovery_installation *value,
    bool require_bound,uint8_t out[256]);
bool ln_n58_recovery_installation_decode(const uint8_t data[256],bool require_bound,
    struct ln_n58_recovery_installation *value);
/* A source image can contain decoder magic literals as well as its descriptor.
 * Count complete valid bound descriptors, not raw magic occurrences. Caller
 * separately authenticates the immutable SRAM image extent and CRC. */
bool ln_n58_recovery_installation_find(const uint8_t *source,unsigned bytes,
    struct ln_n58_recovery_installation *value);
/* Independently authenticated installed descriptor/region admission is still
 * required. Matching this CPU identity does not discover or admit membership. */
bool ln_n58_recovery_installation_matches(const struct ln_n58_recovery_installation *value,
    const struct ln_n58_recovery_root *root);
/* Exact complete LNOS image SHA + standard header/payload CRC and build/range
 * checks, before any executable copy/handoff. The current native Boot bringup
 * image has no persistent recovery implementation and does not qualify as R.
 * Caller owns immutable image bytes and staging admission. info/output remains
 * unchanged on rejection. No code is executed or copied by this function. */
bool ln_n58_recovery_installation_image(const struct ln_n58_recovery_installation *value,
    const uint8_t *image,unsigned bytes,struct ln_image_info *info);
#endif
