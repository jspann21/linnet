#ifndef LINNET_S5L8720_NATIVE_BOOT_H
#define LINNET_S5L8720_NATIVE_BOOT_H
#include "targets/nano4g-n58s/bootstrap/native_boot_handoff.h"
/* Native-storage OS entry only, before BSS initialization. Does not initialize
 * storage or write NAND. Refusal returns to the verified SRAM source or resets. */
void ln_n58_native_boot_admit(void);
/* Boot-local executing-image proof. Fresh physical Root/INS2/R/data admission
 * and real runtime readiness are still mandatory before writes or HEALTHY. */
bool ln_n58_native_boot_snapshot(struct ln_n58_native_boot_handoff *out);
#define LN_N58_RECOVERY_UPDATE_OFFSET 0x5c0u
#define LN_N58_RECOVERY_UPDATE_READY 0x31505552u
bool ln_n58_native_boot_paired_recovery(void);
struct ln_image_info;
/* Both callers authenticate the complete on-flash image before entry. */
_Noreturn void ln_n58_platform_enter_recovery(const uint8_t *image,const struct ln_image_info *info,
    unsigned slot_bytes);
#endif
