#ifndef LINNET_N58_NATIVE_WAL_SCAN_H
#define LINNET_N58_NATIVE_WAL_SCAN_H
#include "native_wal.h"
enum ln_n58_wal_page {
    LN_N58_WAL_RAW_FF=1,LN_N58_WAL_OTHER=2,LN_N58_WAL_PRISTINE=3,
    LN_N58_WAL_CORRECTED=4,LN_N58_WAL_UNREADABLE=5,LN_N58_WAL_UNCERTAIN=6
};
enum ln_n58_wal_scan_result {
    LN_N58_WAL_SCAN_OFF=0,LN_N58_WAL_SCAN_SELECTED=1,
    LN_N58_WAL_SCAN_EMPTY=2,LN_N58_WAL_SCAN_ORPHANS=3,LN_N58_WAL_SCAN_FAILED=4
};
struct ln_n58_wal_identity {
    struct ln_n58_wal_lease lease;
    uint8_t sha256[32];
    uint32_t members,pristine,location[3];
};
struct ln_n58_wal_scan {
    struct ln_n58_wal_policy policy;
    struct ln_n58_wal_identity identity[LN_N58_WAL_UNITS];
    struct ln_n58_wal_identity selected;
    uint64_t maximum_any;
    uint32_t epoch,next,count,error,result,high_water[LN_N58_WAL_UNITS];
    uint32_t unit_identity[LN_N58_WAL_UNITS],unreadable[3],damaged[3];
    bool active,complete,unsafe_latched;
};
/* Original read-only NativeWAL lease inventory, NOT Root4 boot-tail selection.
 * ZERO once at reset; strict RAM epoch/order. Scan ALL128 physical pages of
 * EVERY independently admitted INIT metadata unit. Native owner supplies exact
 * whole media-BCH decoded4096 bytes and physical member identity, not a host
 * status. OTHER/torn pages consume high water; FF is complete physical FF.
 * Each erase incarnation can contain only ONE valid lease identity. A new
 * identity requires complete verified erase, so conflicting identities within
 * one unit refuse. Duplicate exact headers are allowed; pristine preferred.
 * BASE fragments occupy the prefix from page0; lease headers follow that span.
 * At most one NEW unreadable metadata unit beyond the selected lease's
 * monotone retirement set is supported. Retired units must NEVER be erased or
 * reused, including when they return readable. Model672 extends the original
 * single-global-failure model; two fresh failures are refused before fallback.
 * The actual bad-block/legacy VFL closure owner remains unimplemented.
 * UNCERTAIN DMA permanently quarantines until reset. No I/O/write permission.
 * Complete exact2of3 quorum selects recovery-only lease; masks retain pristine
 * distinction. maximum_any includes single orphans and MUST be reserved before
 * erase/retry. EMPTY/ORPHANS never admit legacy FAT, a pool or ordinary writes;
 * special INIT baseline proof/recovery owner is still missing.
 * Complete BASE snapshot/readback/state grammar must independently validate
 * before any head/data use. No full-snapshot availability is inferred here. */
bool ln_n58_wal_scan_begin(struct ln_n58_wal_scan *scan,const struct ln_n58_wal_policy *policy,uint32_t epoch);
bool ln_n58_wal_scan_page(struct ln_n58_wal_scan *scan,uint32_t epoch,unsigned unit,unsigned page,
    enum ln_n58_wal_page status,const uint8_t decoded[4096]);
bool ln_n58_wal_scan_finish(struct ln_n58_wal_scan *scan,uint32_t epoch);
/* Canonical selected lease reconstruction and exact full-SHA check. Does NOT
 * validate its BASE snapshot, head namespace, group/prefix or write admission.
 * Output only when SELECTED; no counter proposal may wrap/exhaust64 bits. */
bool ln_n58_wal_scan_selected(const struct ln_n58_wal_scan *scan,uint32_t epoch,uint8_t lease[4096]);
bool ln_n58_wal_scan_next_lease(const struct ln_n58_wal_scan *scan,uint32_t epoch,uint64_t *number);
#endif
