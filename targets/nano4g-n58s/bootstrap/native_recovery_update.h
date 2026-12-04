#ifndef LINNET_N58_NATIVE_RECOVERY_UPDATE_H
#define LINNET_N58_NATIVE_RECOVERY_UPDATE_H
#include <stdbool.h>
#include "boot/include/linnet_boot.h"
/* Call only on an OS image already admitted by the confirmed native Root.
 * The envelope is immutable data within that OS slot. Returns the exact
 * Recovery image and its validated entry point, or leaves outputs untouched. */
bool ln_n58_native_recovery_update(const uint8_t *os,unsigned bytes,
    const uint8_t fallback_sha256[32],const uint8_t **recovery,struct ln_image_info *info);
/* Validate the nonresident suffix before the booted OS initializes its BSS. */
bool ln_n58_native_recovery_update_tail(const uint8_t *record,unsigned bytes,
    const uint8_t fallback_sha256[32],const uint8_t **recovery,struct ln_image_info *info);
#endif
