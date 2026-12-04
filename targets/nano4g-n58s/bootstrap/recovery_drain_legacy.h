#ifndef LINNET_N58_RECOVERY_DRAIN_LEGACY_H
#define LINNET_N58_RECOVERY_DRAIN_LEGACY_H
#include "recovery_drain_plan.h"
#define LN_N58_DRAIN_LEGACY_RECORDS 13u
#define LN_N58_DRAIN_LEGACY_BYTES (LN_N58_DRAIN_LEGACY_RECORDS*4112u)
/* CPU serializer only. The complete witness/layout must eventually be inside
 * the replicated DRAIN plan, independently physically admitted by its owner.
 * This candidate neither binds that future extension nor grants NAND writes.
 * A whole current/old R-group hash and exact difference bitmap are required;
 * no page payload is synthesized. Sparse log pages are written and verified
 * separately before the superseded current group can be erased/released.
 * Original counter/statistics/unused/pointer bytes remain opaque and exact.
 * Historical wear counters are preserved, not claimed as current erase counts.
 */
struct ln_n58_drain_legacy_layout {
    uint32_t control_block,control_usn;
    uint32_t r_logical,old_block,old_sequence,current_block,log_block,log_sequence;
    uint8_t old_sha256[32],current_sha256[32],difference[64];
};
struct ln_n58_drain_legacy_work {
    struct ln_n58_recovery_root root;
    uint8_t canonical[4096],projection[4096],context[4096];
    uint32_t error;
};
/* Produce all twelve retained reference records plus the new commit. Records
 * contain4096 payload+10 metadata+LE32 virtual-page+FF2. Exactly4CE/512pages,
 * usable<=4096 and twelve references; reject other profiles. Fixed target is
 * one existing control block, excluding the source commit block. No allocator,
 * physical observations, VFL update, Root transition or close authority.
 * Disjoint exclusive buffers. Failure may change work/output; discard both.
 */
bool ln_n58_drain_legacy_build(const struct ln_n58_drain_plan_view *,
    const struct ln_n58_drain_legacy_layout *,struct ln_n58_drain_legacy_work *,
    uint8_t out[LN_N58_DRAIN_LEGACY_BYTES]);
#endif
