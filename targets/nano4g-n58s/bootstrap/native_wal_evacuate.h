#ifndef LINNET_N58_NATIVE_WAL_EVACUATE_H
#define LINNET_N58_NATIVE_WAL_EVACUATE_H
#include "native_wal_mutate.h"
struct ln_n58_wal_evacuate_work {
    struct ln_n58_wal_mutate_work transaction;
    uint8_t data[4096];
};
struct ln_n58_wal_evacuate {
    struct ln_n58_wal_publish *live;
    struct ln_n58_wal_evacuate_work *work;
    struct ln_n58_wal_baseline base;
    uint8_t head_sha256[32],encoded_sha256[32];
    uint32_t epoch,phase,error,victim,target,source_page,copied,pages,member,verified,corrected_bits;
    bool active,complete,unsafe_latched,head_phase;
};
/* Bulk, byte-preserving evacuation of one fragmented full native DATA unit
 * into a wholly FF empty DATA reserve, at most127 committed pages. Ordinary
 * COW admission preserves one such reserve. Exact source BCH/LPN/USN/B1 is
 * verified; re-encode using TARGET CE parity, preserving original data/USN.
 * Each target page gets full FF proof and pristine complete raw readback.
 * ALL copied data+idle precede FIRST generation1 head. The complete new body
 * switches ALL victim membership at once; all3 heads+idle precede complete.
 * No partial-copy head is ever published, so a cut before the first head leaves
 * an empty-membership destination that the qualified DATA reclaimer can erase.
 * No source is erased here. Recover exact selected head, publish a NEW lease
 * carrying its zero-victim membership, then use DATA reclaim/allocator reset.
 * Fully live units need baseline merge; this helper refuses them. Unknown DMA,
 * missing source or data mismatch never grants stale success or erasure.
 * Native frozen writer/admission/pin requirements are unchanged. Controller
 * binding is separately gated; no startup/USB evacuation caller is connected.
 * One physical operation per step; one mutation per fresh lease.
 * ZERO once at reset, exclusive/disjoint state/work/retained inputs. */
bool ln_n58_wal_evacuate_begin(struct ln_n58_wal_evacuate *evacuation,
    struct ln_n58_wal_publish *live,struct ln_n58_wal_evacuate_work *work);
bool ln_n58_wal_evacuate_step(struct ln_n58_wal_evacuate *evacuation,uint32_t epoch);
#endif
