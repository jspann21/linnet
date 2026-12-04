#ifndef LINNET_N58_RECOVERY_BOOT_H
#define LINNET_N58_RECOVERY_BOOT_H
#include "recovery_root.h"
#include "boot_journal.h"
struct ln_n58_recovery_boot_work {
    struct ln_n58_recovery_root root;
    uint8_t projection[4096];
};
/* Root4-specific canonical binding of shared Boot transitions. Validates the
 * exact Root4 expected head and complete release LNOS before offers/attempts;
 * immutable R/ABI/pins/map/nonce are retained verbatim. No v3 publication or
 * Root3 authoritative projection is involved. No I/O/slot-mask admission, image
 * flush, durable state, runtime readiness or entry/healthy ACK is supplied.
 * Source phase must be STABLE; all physical Root/map/owner barriers belong to
 * the native owner and Root4 publisher. The same request argument/ownership
 * rules as boot_journal.h apply. REFUSED/UNCHANGED leave output unchanged. */
enum ln_n58_boot_change_result ln_n58_recovery_boot_prepare(const uint8_t source[4096],
    const struct ln_n58_boot_change *request,const uint8_t *image,unsigned bytes,
    struct ln_n58_recovery_boot_work *work,uint8_t out[4096]);
/* Same complete validation with bounded CRC/SHA progress service. The callback
 * retains every input and must not reenter the native owner or mutate image. */
enum ln_n58_boot_change_result ln_n58_recovery_boot_prepare_progress(const uint8_t source[4096],
    const struct ln_n58_boot_change *request,const uint8_t *image,unsigned bytes,
    struct ln_n58_recovery_boot_work *work,uint8_t out[4096],
    void (*progress)(void *context),void *context);
#endif
