#ifndef LINNET_N58_RECOVERY_PLAN_LZ4_H
#define LINNET_N58_RECOVERY_PLAN_LZ4_H
#include <stdbool.h>
#include <stdint.h>
#define LN_N58_PLAN_STORED_MAX (40u*1404u)
#define LN_N58_PLAN_EXPANDED_MAX (0x100000u+0x8000u)
/* CPU-only decoder for an independently authenticated recovery-plan block.
 * No allocation, I/O, executable-image admission or ownership is supplied.
 * Source/output must be disjoint, exclusively retained and immutable across
 * both passes. Validate the complete token graph before the first store;
 * malformed streams and invalid extents leave output unchanged. A successful
 * decode still requires full source-record hashes and native state validation.
 * The final sequence is literal-only with zero unused match bits; no trailing
 * data or implicit output padding is accepted. */
bool ln_n58_recovery_plan_unpack(const uint8_t *source,unsigned stored,
    uint8_t *output,unsigned expanded);
#define LN_N58_PLAN_PACK_SLOTS (1u<<14)
unsigned ln_n58_recovery_plan_pack(const uint8_t *,unsigned,uint8_t *,unsigned,
    uint32_t table[LN_N58_PLAN_PACK_SLOTS]);
#endif
