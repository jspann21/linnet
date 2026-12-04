#ifndef LINNET_N58_RECOVERY_DRAIN_FRAME_H
#define LINNET_N58_RECOVERY_DRAIN_FRAME_H
#include "recovery_plan_lz4.h"
#define LN_N58_DRAIN_FRAME_BYTES 1536u
#define LN_N58_DRAIN_FRAGMENT_BYTES 1404u
struct ln_n58_drain_reference {
    uint32_t bytes,fragments;
    uint8_t sha256[32],installation_id[32],mount_nonce[32];
};
/* CPU framing only. The reference must come from the selected DRAIN Root's
 * complete validated context, never an orphan plan or a host transaction.
 * Canonical framing and full-plan hashing do not validate the plan's contents,
 * prove physical copies or grant program/erase/close authority. A future owner
 * must independently recover all three pristine complete replicas before any
 * destructive operation. Buffers are disjoint and exclusively retained.
 * Rejected calls preserve every output. */
bool ln_n58_drain_reference_valid(const struct ln_n58_drain_reference *reference);
bool ln_n58_drain_frame_encode(const struct ln_n58_drain_reference *reference,
    const uint8_t *plan,unsigned member,unsigned index,uint8_t frame[1536]);
bool ln_n58_drain_frame_decode(const struct ln_n58_drain_reference *reference,
    const uint8_t frame[1536],unsigned member,unsigned index,
    uint8_t fragment[1404],unsigned *copied);
#endif
