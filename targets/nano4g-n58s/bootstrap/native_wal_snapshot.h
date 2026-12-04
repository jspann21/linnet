#ifndef LINNET_N58_NATIVE_WAL_SNAPSHOT_H
#define LINNET_N58_NATIVE_WAL_SNAPSHOT_H
#include "native_wal_scan.h"
struct ln_n58_wal_snapshot {
    struct ln_n58_wal_policy policy;
    struct ln_n58_wal_lease lease;
    uint8_t lease_sha256[32];
    uint8_t *data;
    uint32_t epoch,next,error,parts,union_parts[2],parts_seen[3][2],pristine[3][2];
    uint32_t complete_mask,pristine_mask,damaged_mask,unreadable_mask;
    bool active,complete,unsafe_latched;
};
/* Pure exact-BASE assembler AFTER selected NativeWAL lease quorum. No I/O,
 * old-lease fallback, data/head admission or write permission. Native owner
 * supplies full media-BCH reads from selected physical member units, their
 * prefix pages0..parts-1. A complete exact SHA is mandatory; fragment CRC is
 * insufficient. Missing/corrected copies may form a matching union, which is
 * distinct from complete/pristine independent replicas. Conflicts and full-SHA
 * substitution refuse. No BASE state grammar is implemented here; even valid
 * assembled bytes must pass that independent native parser before any use.
 * ZERO once at reset, strict epoch, exclusively retained/disjoint CPU buffers.
 * A failed operation can leave PARTIAL data; never interpret until complete.
 * UNCERTAIN quarantines until hardware reset. Existing staging/memory/DMA
 * reservations and physical source/admission are the future I/O owner's job. */
bool ln_n58_wal_snapshot_begin(struct ln_n58_wal_snapshot *snapshot,
    const struct ln_n58_wal_scan *selected,uint32_t epoch,uint8_t *data,unsigned bytes);
bool ln_n58_wal_snapshot_next(const struct ln_n58_wal_snapshot *snapshot,unsigned *unit,unsigned *page);
bool ln_n58_wal_snapshot_page(struct ln_n58_wal_snapshot *snapshot,uint32_t epoch,unsigned unit,unsigned page,
    enum ln_n58_wal_page status,const uint8_t wire[4096],uint8_t fragment[LN_N58_WAL_SNAPSHOT_DATA]);
bool ln_n58_wal_snapshot_finish(struct ln_n58_wal_snapshot *snapshot,uint32_t epoch);
#endif
