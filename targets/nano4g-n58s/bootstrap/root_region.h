#ifndef LINNET_N58_ROOT_REGION_H
#define LINNET_N58_ROOT_REGION_H
#include "journal_scan.h"
#include "boot/include/sha256.h"
enum ln_n58_region_read {LN_N58_REGION_READ=1,LN_N58_REGION_UNREADABLE=2,LN_N58_REGION_UNCERTAIN=3};
struct ln_n58_root_region {
    struct ln_n58_root_scan scan;
    struct ln_sha256 prefix;
    uint8_t prefix_sha256[4][32];
    uint32_t epoch,next,error,prefix_good,prefix_bad,primary_tail_bad,unreadable,corrected[4];
    bool active,complete,unsafe_latched;
};
/* Read-only format/composition inventory, not a NAND write lease. The expected
 * membership/image hashes MUST be independently bound to the executing native
 * loader/installation, authenticated Apple artifact and fresh VFL/factory/region
 * discovery. This module does not authenticate that descriptor, perform I/O or
 * prove CE independence/exclusion itself. ZERO-INITIALIZE once at hardware reset.
 * A bad victim prefix is reported separately so surviving roots can still be
 * selected during interrupted-GC recovery; it never permits ordinary startup. */
bool ln_n58_root_region_begin(struct ln_n58_root_region *r,
    const struct ln_n58_journal_root *expected,uint32_t epoch);
/* Stream primary then member0/1/2, each row0..127. bank is this ROLE ordinal,
 * not a chip-enable number. Each READ is a successful complete physical read
 * into exclusively owned RAM. Capture padding beyond physical_bytes is ignored.
 * The decoder may correct raw RAM. Scratch sizes: logical1536/canonical4096.
 * UNCERTAIN terminates and quarantines the inventory until hardware reset. */
bool ln_n58_root_region_page(struct ln_n58_root_region *r,uint32_t epoch,unsigned bank,unsigned row,
    enum ln_n58_region_read status,uint8_t raw[4352],uint8_t logical[1536],uint8_t canonical[4096]);
bool ln_n58_root_region_finish(struct ln_n58_root_region *r,uint32_t epoch);
#endif
