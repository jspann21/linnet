#ifndef LINNET_N58_RECOVERY_DRAIN_PLAN_H
#define LINNET_N58_RECOVERY_DRAIN_PLAN_H
#include "recovery_drain_frame.h"
#include "native_wal_baseline.h"
enum ln_n58_drain_plan_error {
    LN_N58_DRAIN_ARGUMENT=1,LN_N58_DRAIN_HEADER,LN_N58_DRAIN_HASH,
    LN_N58_DRAIN_STREAM,LN_N58_DRAIN_ROOT,LN_N58_DRAIN_INIT,
    LN_N58_DRAIN_MAP,LN_N58_DRAIN_LEASE,LN_N58_DRAIN_BASE,LN_N58_DRAIN_UNFLUSHED
};
struct ln_n58_drain_plan_work {
    struct ln_n58_drain_reference reference;
    struct ln_n58_recovery_root root;
    struct ln_n58_context_policy context;
    struct ln_n58_wal_policy policy;
    struct ln_n58_recovery_pins pins;
    struct ln_n58_wal_lease lease;
    struct ln_n58_wal_baseline_work baseline_work;
    struct ln_n58_wal_baseline baseline;
    uint8_t projection[4096];
    uint32_t error,seal;
};
struct ln_n58_drain_plan_view {
    const uint8_t *root,*init,*map,*lease,*base;
    const struct ln_n58_drain_plan_work *work;
    uint32_t expanded_bytes,map_bytes,base_bytes;
};
/* CPU validation of the complete source snapshot, never physical admission.
 * The selected DRAIN context must independently bind reference and its source
 * ACTIVE Root. This checks full hashes and actual Root/INIT/map/lease/BASE
 * grammars, retains every opaque source byte and refuses pending DATA, legacy
 * logs or Boot changes. It cannot prove physical all3 copies, actual merge
 * completion, current controller/VFL state, destination ownership or exact R
 * readback. Those remain mandatory native-owner checks before writes/close.
 * Exclusively retain all inputs/work/output; buffers must be disjoint. False
 * preserves view; work and expanded scratch may change and must be discarded.
 * This format has no ordinary startup, USB or NAND writer integration. */
bool ln_n58_drain_plan_decode(const struct ln_n58_drain_reference *reference,
    const uint8_t *wire,uint8_t *expanded,unsigned capacity,
    struct ln_n58_drain_plan_work *work,struct ln_n58_drain_plan_view *view);
/* Bind a retained validated view to a separately selected canonical DRAIN
 * context and its immediate source ACTIVE Root. This is CPU identity only;
 * it proves no physical copies, target VFL/control state or write authority. */
bool ln_n58_drain_plan_matches(const struct ln_n58_drain_plan_view *view,
    const struct ln_n58_recovery_root *drain,const uint8_t context[4096]);
#endif
