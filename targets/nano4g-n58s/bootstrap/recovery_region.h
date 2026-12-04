#ifndef LINNET_N58_RECOVERY_REGION_H
#define LINNET_N58_RECOVERY_REGION_H
#include "recovery_root_scan.h"
#include "root_region.h" /* Read-status contract only; not its v3 selector. */
struct ln_n58_recovery_region {
    struct ln_n58_recovery_root_scan scan;
    struct ln_sha256 prefix;
    uint8_t prefix_sha256[4][32];
    uint32_t epoch,next,error,prefix_good,prefix_bad,primary_tail_bad,unreadable,corrected[4],prefix_corrected[4];
    bool active,complete,unsafe_latched;
};
/* Root4 composition of exact installed bootstrap, three equal authenticated
 * Apple prefixes, and complete tail namespace. No NAND I/O, VFL/factory/region
 * admission, authentication of expected, program, erase or write lease.
 * ZERO once per hardware reset. Failed victim-prefix restoration is reported
 * separately from surviving Root4 selection; no failed prefix grants normal
 * startup. A non-readable tail cannot establish the highest Root4. */
bool ln_n58_recovery_region_begin(struct ln_n58_recovery_region *region,
    const struct ln_n58_recovery_root *expected,uint32_t epoch,uint8_t scratch[4096]);
/* Stream ROLE primary then member0/1/2, rows0..127. Each complete successful
 * physical Boot-BCH read uses discovered physical_bytes and exclusively owned
 * RAM. The decoder may correct raw RAM; corrected identity remains logically
 * current but never pristine. Scratch4096 is projection-only, not a payload.
 * Status UNCERTAIN quarantines this context until another hardware reset. */
bool ln_n58_recovery_region_page(struct ln_n58_recovery_region *region,uint32_t epoch,
    unsigned role,unsigned row,enum ln_n58_region_read status,uint8_t raw[4352],
    uint8_t logical[1536],uint8_t scratch[4096]);
bool ln_n58_recovery_region_finish(struct ln_n58_recovery_region *region,uint32_t epoch);
#endif
