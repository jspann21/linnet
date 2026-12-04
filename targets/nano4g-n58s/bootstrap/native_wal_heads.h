#ifndef LINNET_N58_NATIVE_WAL_HEADS_H
#define LINNET_N58_NATIVE_WAL_HEADS_H
#include "native_wal_snapshot.h"
struct ln_n58_wal_heads {
    struct ln_n58_wal_policy policy;
    struct ln_n58_wal_lease lease;
    struct ln_n58_wal_head selected;
    uint8_t lease_wire[4096],lease_sha256[32],head_sha256[32];
    uint8_t *wire;
    uint32_t epoch,next,error,members,pristine,damaged_mask,unreadable[3],high_water[3];
    bool active,complete,unsafe_latched;
};
/* Pure read-only highest-head inventory AFTER highest lease selection AND its
 * exact full BASE assembly. Not the Root4 boot-tail reader. Read all128 pages
 * of selected member0/1/2, including their BASE/lease prefix and every tail.
 * Physical source, whole media-BCH decoding and known idle status are native
 * owner's responsibility. Same selected-lease/generation different full bytes
 * conflict; a corrected newest head remains logically selected. No older lease
 * or plausible blank is a fallback. No heads means the exact selected BASE,
 * never ordinary FAT. Caller must validate complete native state/data grammar
 * independently: opaque BASE/head bytes cannot grant execution or writes.
 * Model bound: at most one new unreadable metadata unit beyond this lease's
 * monotone retirement set, combining prior inventory/BASE/head reads. Retired
 * units are never erased/reused. Physical bad-block/close qualification is absent.
 * ZERO once at reset; strict epoch; all buffers exclusively owned/disjoint.
 * UNCERTAIN quarantines until reset. Output can be partial until complete.
 * Even complete HEAD/BASE is recovery-only, not all3 repair, data availability,
 * allocator ownership, flush, next-generation permission or durable ACK.
 * Every reset still needs a NEW lease before any mutation. */
bool ln_n58_wal_heads_begin(struct ln_n58_wal_heads *heads,
    const struct ln_n58_wal_scan *lease,const struct ln_n58_wal_snapshot *base,
    uint32_t epoch,uint8_t selected_wire[4096]);
bool ln_n58_wal_heads_page(struct ln_n58_wal_heads *heads,uint32_t epoch,unsigned unit,unsigned page,
    enum ln_n58_wal_page status,const uint8_t wire[4096]);
bool ln_n58_wal_heads_finish(struct ln_n58_wal_heads *heads,uint32_t epoch);
#endif
