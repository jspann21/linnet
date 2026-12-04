#ifndef LINNET_N58_NATIVE_WAL_H
#define LINNET_N58_NATIVE_WAL_H
#include "recovery_context.h"
#define LN_N58_WAL_UNITS 80u
#define LN_N58_WAL_SNAPSHOT_DATA 3932u
#define LN_N58_WAL_SNAPSHOT_PARTS 64u
#define LN_N58_WAL_SNAPSHOT_MAX (LN_N58_WAL_SNAPSHOT_DATA*LN_N58_WAL_SNAPSHOT_PARTS)
#define LN_N58_WAL_BODY_MAX 3836u
struct ln_n58_wal_unit {uint16_t block;uint8_t ce,reserved;};
struct ln_n58_wal_policy {
    struct ln_n58_context_policy context;
    uint8_t init_sha256[32];
    uint32_t units;
    struct ln_n58_wal_unit unit[LN_N58_WAL_UNITS];
    uint32_t seal;
};
struct ln_n58_wal_lease {
    uint64_t number;
    uint32_t snapshot_bytes;
    uint16_t members[3],reserved;
    uint8_t snapshot_sha256[32],parent_sha256[32],retired[10],padding[2];
};
struct ln_n58_wal_head {
    uint32_t generation,body_bytes;
    uint8_t parent_sha256[32];
};
/* Private NativeWAL ENVELOPES ONLY. No full snapshot/overlay state grammar,
 * data availability, root selection, write lease, program/erase, mutation or
 * ACK is supplied. Policy MUST come from independently admitted selected OPEN
 * INIT context and physical metadata ownership. DRAIN is never an INIT policy.
 * Four-CE Root placement only; unknown/larger plans explicitly refused.
 * Metadata domains are physical erase units, distinct from virtual blocks.
 * Seal detects accidental RAM changes, never authenticates host-supplied state.
 * All buffers exclusively retained/disjoint; outputs unchanged on rejection. */
bool ln_n58_wal_policy_build(const struct ln_n58_context_policy *context,
    const uint8_t init[4096],const uint8_t sha256[32],struct ln_n58_wal_policy *policy);
bool ln_n58_wal_policy_valid(const struct ln_n58_wal_policy *policy);
/* Conditional metadata fault bound: retired units are monotone and NEVER
 * erased/reused by the native owner, even if they become readable again.
 * Allow at most one additional unreadable unit beyond the selected lease's
 * retirement set. NULL lease is initial/no-quorum, with no retired authority.
 * Pure membership check; physical failure/admission and permanent legacy VFL
 * exclusion before close are not established. See protocol model672. */
bool ln_n58_wal_unreadable_valid(const struct ln_n58_wal_policy *policy,
    const struct ln_n58_wal_lease *selected,const uint32_t unreadable[3]);
unsigned ln_n58_wal_snapshot_parts(unsigned bytes);
/* Same canonical lease in all3 members; physical source establishes membership.
 * BASE snapshot ALL3 readback precedes FIRST lease. ALL3 lease+idle precedes any
 * mutation. Reader needs exact2of3 quorum for recovery, then repair/rotation.
 * Reserve maximum ANY valid lease number, including single orphans, before
 * erase/retry. Every reset needs a new lease before writes, fencing unseen
 * per-lease head counters. The separate native publisher executes these
 * barriers; the codec itself grants no physical ownership.
 * Retired units never include current members. Model672 and the native callback
 * publisher require monotone retirement, never reusing returned retired units,
 * at most one additional unreadable domain and seven nonretired domains before
 * new mutation admission. A codec alone establishes none of those histories,
 * physical bad-block decisions or permanent legacy VFL exclusion before close. */
/* Require the unreadable metadata bitmap to be wholly covered by the exact
 * valid lease's existing retired set. Selected live records remain separate
 * pristine barriers; this never admits a newly unreadable domain. */
bool ln_n58_wal_unreadable_retired(const struct ln_n58_wal_policy *policy,
    const struct ln_n58_wal_lease *lease,const uint32_t unreadable[3]);
bool ln_n58_wal_lease_encode(const struct ln_n58_wal_policy *policy,
    const struct ln_n58_wal_lease *lease,uint8_t out[4096]);
bool ln_n58_wal_lease_decode(const struct ln_n58_wal_policy *policy,
    const uint8_t wire[4096],struct ln_n58_wal_lease *lease);
/* Complete bounded head envelope. Body remains opaque here: the native
 * state owner MUST validate complete mappings/committed membership/allocator/
 * bad-block/VFL/reclamation grammar before recovery or publication. For head1,
 * parent binds BASE snapshot SHA; later parent is previous complete head SHA.
 * Complete DATA readback+idle precedes FIRST head; ALL3 heads+idle beforeACK.
 * No partial head may authorize another mutation before repair/new lease. */
bool ln_n58_wal_head_encode(const struct ln_n58_wal_policy *policy,
    const uint8_t lease[4096],const struct ln_n58_wal_head *head,
    const uint8_t *body,uint8_t out[4096]);
bool ln_n58_wal_head_decode(const struct ln_n58_wal_policy *policy,
    const uint8_t lease[4096],const uint8_t wire[4096],struct ln_n58_wal_head *head);
/* Typed BASE snapshot fragments; full assembled SHA and actual state grammar
 * are mandatory after assembly. No fragment CRC/partial bytes are authority.
 * At most64 fragments, all in a128-page admitted physical unit per replica.
 * This is a format bound, not a captured unit capacity/address constant. */
bool ln_n58_wal_snapshot_encode(const struct ln_n58_wal_policy *policy,
    const uint8_t *snapshot,unsigned bytes,unsigned index,uint8_t out[4096]);
/* CPU formatter for a frozen snapshot whose complete digest the exclusive
 * caller already verified. Does not validate that digest or grant IO. The
 * reclaim PREFIX owner retains full-source checks before any erase/credit;
 * ordinary publication continues to use the full hashing encoder above. */
bool ln_n58_wal_snapshot_encode_digest(const struct ln_n58_wal_policy *policy,
    const uint8_t *snapshot,unsigned bytes,unsigned index,const uint8_t sha256[32],uint8_t out[4096]);
bool ln_n58_wal_snapshot_decode(const struct ln_n58_wal_policy *policy,
    unsigned bytes,const uint8_t sha256[32],unsigned index,const uint8_t wire[4096],
    uint8_t fragment[LN_N58_WAL_SNAPSHOT_DATA],unsigned *copied);
#endif
