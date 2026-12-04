#ifndef LINNET_N58_RECOVERY_ROOT_SCAN_H
#define LINNET_N58_RECOVERY_ROOT_SCAN_H
#include "recovery_root.h"
#include "journal_scan.h"
/* Existing scan error codes1..6 are shared; known-idle unreadable namespace
 * has its own error, distinct from a DMA/controller uncertainty quarantine. */
#define LN_N58_RECOVERY_ROOT_SCAN_UNREADABLE 7u
/* Root4 has its own reader. Never submit this inventory to the v3 publisher.
 * Independent installation/region admission precedes begin. ZERO once after
 * hardware reset; controller uncertainty latches until another hardware reset.
 * A RAM epoch fences delayed callbacks; it is not a persistent generation. */
struct ln_n58_recovery_root_scan {
    struct ln_n58_recovery_root membership,latest;
    struct ln_n58_root_identity seen[3*126];
    uint8_t latest_digest[32];
    uint32_t epoch,error,capacity,next,identities,latest_mask,latest_pristine_mask;
    uint32_t damaged_mask,unreadable_mask,high_water[3],free_pages[3],latest_page[3];
    bool active,complete,unsafe_latched;
};
bool ln_n58_recovery_root_scan_begin(struct ln_n58_recovery_root_scan *scan,
    const struct ln_n58_recovery_root *membership,uint32_t epoch,uint8_t scratch[4096]);
/* Visit EVERY physical tail page in member/ordinal order. Status has the same
 * raw whole-page FF, pristine/corrected Boot-BCH and known-idle requirements as
 * journal_scan.h. Map fragments and other non-Root records are consumed pages,
 * never a selector or a reason to use a prior Root. Unknown/unreadable namespace
 * cannot prove its highest Root: finish refuses any unreadable tail page.
 * A valid foreign Root or same-epoch conflicting identity aborts the inventory.
 * Canonical CRC-valid map/context envelopes consume tail space without being
 * classified as damaged Roots. Their dedicated readers still authenticate and
 * assemble the selected Root's exact records; envelope framing gives no grant.
 * Scratch is4096 disjoint bytes; output fields are only reviewable after finish. */
bool ln_n58_recovery_root_scan_page(struct ln_n58_recovery_root_scan *scan,uint32_t epoch,
    unsigned member,unsigned ordinal,enum ln_n58_root_page status,
    const uint8_t frame[1536],uint8_t scratch[4096]);
bool ln_n58_recovery_root_scan_finish(struct ln_n58_recovery_root_scan *scan,uint32_t epoch);
/* CLOSED publication must have reached every member before Apple/ordinary
 * admission. One/two highest CLOSED copies describe an interrupted close.
 * Its already-proved legacy-compatible storage may be read ONLY to load exact
 * recovery R and repair the remaining copies, never to enter Apple/normal OS.
 * This checks the completed native inventory only; fresh prefix, idle and
 * exact legacy FAT/R verification remain the caller's prerequisites. */
bool ln_n58_recovery_root_scan_closed(const struct ln_n58_recovery_root_scan *scan,uint32_t epoch);
/* Extract ONLY the selected OPEN root's exact R map policy/reference. It does
 * not select another root if map assembly/R verification fails. Even CLOSED
 * selection needs independent legacy/FAT/R proof before its recovery-only
 * handoff. No result authorizes Apple, normal OS, native mutation or erasure. */
bool ln_n58_recovery_root_scan_map(const struct ln_n58_recovery_root_scan *scan,
    uint32_t epoch,struct ln_n58_recovery_policy *policy,struct ln_n58_recovery_reference *reference);
#endif
