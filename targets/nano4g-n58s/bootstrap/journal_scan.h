#ifndef LINNET_N58_JOURNAL_SCAN_H
#define LINNET_N58_JOURNAL_SCAN_H
#include "journal_frame.h"
enum ln_n58_root_page {
    LN_N58_ROOT_RAW_FF=1,LN_N58_ROOT_FRAME=2,LN_N58_ROOT_DAMAGED=3,
    LN_N58_ROOT_UNREADABLE=4,LN_N58_ROOT_UNCERTAIN=5,LN_N58_ROOT_CORRECTED_FRAME=6
};
enum ln_n58_root_scan_error {
    LN_N58_ROOT_SCAN_OK=0,LN_N58_ROOT_SCAN_ARGUMENT=1,LN_N58_ROOT_SCAN_ORDER=2,
    LN_N58_ROOT_SCAN_FOREIGN=3,LN_N58_ROOT_SCAN_CONFLICT=4,
    LN_N58_ROOT_SCAN_UNCERTAIN=5,LN_N58_ROOT_SCAN_EMPTY=6
};
struct ln_n58_root_identity {uint64_t epoch;uint8_t digest[32];};
struct ln_n58_root_scan {
    struct ln_n58_journal_root membership,latest;
    struct ln_n58_root_identity seen[3*126];
    uint8_t latest_digest[32];
    uint32_t error,capacity,next,identities,latest_mask,damaged_mask,unreadable_mask;
    uint32_t latest_pristine_mask; /* logical latest_mask also includes corrected frames */
    uint32_t high_water[3],free_pages[3],latest_page[3]; /* ordinal+1,0=absent */
    bool complete;
};
/* Caller owns this workspace and a disjoint4096-byte scratch buffer. Membership
 * must come from independently admitted installation/region evidence, never by
 * first selecting a possibly stale root. Scanning is read-only and confers no
 * image, erase, mount, boot or write authority. */
bool ln_n58_root_scan_begin(struct ln_n58_root_scan *scan,const struct ln_n58_journal_root *membership);
/* Visit EVERY tail page, member0 then1 then2, ordinal0..capacity-1. RAW_FF means
 * successful complete raw-physical-page FF proof, never decoded1536-byte FF or
 * an ECC/read failure. UNREADABLE requires proved idle DMA; UNCERTAIN terminates
 * the scan and all subsequent I/O must be blocked by the caller. FRAME requires
 * an uncorrected complete physical Boot-BCH read. CORRECTED_FRAME retains full
 * freshness/identity evidence but cannot stand in for a pristine physical copy.
 * Native admission supplies this distinction; never infer it from decoded data
 * alone or hash raw RAM after correction as though it were the physical read. */
bool ln_n58_root_scan_page(struct ln_n58_root_scan *scan,unsigned member,unsigned ordinal,
    enum ln_n58_root_page status,const uint8_t frame[1536],uint8_t scratch[4096]);
/* Latest identity is recoverable only after the entire scan. Even full latest
 * replication is not normal boot admission: artifacts, raw source, pending GC,
 * reserve, controller and mutable media prerequisites still require proof. */
bool ln_n58_root_scan_finish(struct ln_n58_root_scan *scan);
#endif
