#ifndef LINNET_N58_VFL_RETIREMENT_SEQUENCE_H
#define LINNET_N58_VFL_RETIREMENT_SEQUENCE_H
#include "vfl_transition.h"
#define LN_N58_VFL_RETIREMENT_MAX 8u
struct ln_n58_vfl_sequence_source {
    uint8_t data[4096],metadata[10],reserved[2];
    uint32_t row;
};
struct ln_n58_vfl_retirement_target { uint32_t ce,virtual_block,failed_physical; };
struct ln_n58_vfl_retirement_step {
    uint32_t ce;
    struct ln_n58_vfl_change change;
    struct ln_n58_vfl_prepared prepared;
};
struct ln_n58_vfl_retirement_sequence {
    uint32_t count;
    struct ln_n58_vfl_retirement_step step[LN_N58_VFL_RETIREMENT_MAX];
};
/* Pure, bounded future sequence, never physical admission. The complete
 * independently authenticated retired set must be supplied by the terminal
 * owner in increasing (CE,virtual block) order. This component does not select
 * that set or prove its completeness. All inputs and output are disjoint.
 *
 * First use of a CE rotates to its next inactive ring and requires whole erase.
 * Later uses append one eight-copy group to the prior prepared context. EACH
 * predecessor must actually be written, verified, known idle and freshly
 * rediscovered before issuing its successor. Future rows in this CPU output
 * supply no ownership, erased-row, attempt-fence, NAND or restart authority.
 * Each step preserves all opaque bytes and the admitted control triplet via
 * the existing one-way transformer. No spare is allowed to be another retired
 * target. Unsupported capacity, bad factory spare or exhausted counters refuse.
 * False invalidates the entire output; no prefix is a usable partial plan. */
bool ln_n58_vfl_retirement_sequence_prepare(
    const struct ln_n58_vfl_sequence_source source[4],
    const struct ln_n58_factory_bbt factory[4],const uint16_t controls[3],
    const struct ln_n58_vfl_retirement_target *,unsigned count,
    struct ln_n58_vfl_retirement_sequence *);
#endif
