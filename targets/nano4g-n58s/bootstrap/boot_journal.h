#ifndef LINNET_N58_BOOT_JOURNAL_H
#define LINNET_N58_BOOT_JOURNAL_H
#include "journal_root.h"
enum ln_n58_boot_change_kind {
    LN_N58_BOOT_OFFER=1,LN_N58_BOOT_ATTEMPT=2,LN_N58_BOOT_RESET=3,LN_N58_BOOT_HEALTHY=4
};
enum ln_n58_boot_change_result {
    LN_N58_BOOT_CHANGE_REFUSED=0,LN_N58_BOOT_CHANGE_PREPARED=1,LN_N58_BOOT_CHANGE_UNCHANGED=2
};
struct ln_n58_boot_change {
    uint8_t expected_root_sha256[32],operation_id[32];
    uint32_t kind,slot,valid_slots,readiness;
};
struct ln_n58_boot_change_work {struct ln_n58_journal_root root;};
/* Pure binding of the existing shared Boot transitions to one exact root head.
 * No NAND I/O, boot decision, durable publication/flush, image allocation or
 * execution authority is provided. The native owner MUST independently admit
 * the source (including complete three-copy repair), immutable image readback,
 * valid_slots for this boot, and actual running-slot/readiness observations.
 * A caller/USB-supplied mask or readiness value is never hardware evidence.
 * OFFER/ATTEMPT require the complete LNOS image including its128-byte header.
 * Only release N58 images fit this private candidate policy; LNN4DEV is refused.
 * RESET/HEALTHY require image=NULL/bytes=0. RESET uses slot=NO_SLOT; unused
 * valid_slots/readiness fields must be zero. Buffers remain exclusively owned.
 * PREPARED writes a candidate only. It MUST be fully published/read back before
 * entry or health/update acknowledgement. UNCHANGED and REFUSED leave out intact.
 * Requests whose expected head advanced are refused, never reapplied to a new
 * state. Preserve/reconcile the originally prepared root for uncertain retries. */
enum ln_n58_boot_change_result ln_n58_boot_change_prepare(const uint8_t source[4096],
    const struct ln_n58_boot_change *request,const uint8_t *image,unsigned bytes,
    struct ln_n58_boot_change_work *work,uint8_t out[4096]);
#endif
