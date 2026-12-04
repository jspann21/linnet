#ifndef LINNET_N58_NATIVE_WAL_IO_H
#define LINNET_N58_NATIVE_WAL_IO_H
#include "native_wal_mount.h"
#include "native_wal_mutate.h"

#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* CPU-only retained publication/merge allocation, disjoint from all caller I/O. */
extern uint8_t ln_n58_os_media_snapshot[LN_N58_WAL_SNAPSHOT_MAX];
#endif

enum ln_n58_wal_io_op {LN_N58_WAL_IO_READ=1,LN_N58_WAL_IO_WRITE,LN_N58_WAL_IO_FLUSH};
enum ln_n58_wal_io_error {
    LN_N58_WAL_IO_OK=0,LN_N58_WAL_IO_TIMEOUT,LN_N58_WAL_IO_CANCELED,
    LN_N58_WAL_IO_MEDIA,LN_N58_WAL_IO_FENCED
};
struct ln_n58_wal_io_result {uint32_t error,sectors_done,detail;bool fenced,unsafe_latched;};
struct ln_n58_wal_io_work {
    struct ln_n58_wal_mutate_work transaction[2];
    _Alignas(32) uint8_t payload[2][4096],read[4096];
};
struct ln_n58_wal_io {
    struct ln_n58_wal_mount *mount;
    struct ln_n58_wal_publish *live;
    struct ln_n58_wal_io_work *work;
    struct ln_n58_wal_mutate transaction[2];
    struct ln_n58_recovery_root root;
    struct ln_n58_wal_io_result result;
    uint8_t root_sha256[32],*buffer;
    uint64_t sector;
    uint32_t epoch,op,sectors,completed,deadline,slice,slot,stop,read_page,read_sequence;
    bool opened,busy,pending,mutating,have_head,fenced,unsafe_latched,read_valid;
};
/* Reset eligibility only after a retired, unmapped READ; no I/O admission. */
bool ln_n58_wal_io_read_fault_idle(struct ln_n58_wal_io *,uint32_t epoch);
/* Bounded native block owner for an independently admitted ACTIVE mount and
 * a freshly published NEW lease. The exact source/controller/pins/Root/INS2/R
 * admission, frozen owners and complete namespace/data inventory MUST already
 * exist; this constructor grants none of them. INITIAL/DRAIN, partial Root
 * mirrors, another source/epoch or a previously used lease refuse.
 *
 * Callers retain immutable source/destination buffers through take(). At most
 * eight 512-byte MEDIA-relative sectors per request; crossing a 4KiB boundary
 * creates distinct transactions and precise partial completion counts. A poll
 * performs at most one physical read/program/idle operation. Start issues no I/O.
 * READ publishes only a completely verified page slice. WRITE preserves other
 * sectors, verifies DATA and all3 HEAD copies plus idle, then adopts the exact
 * view BEFORE counting sectors complete. FLUSH issues a real idle barrier after
 * all accepted writes have completed; no outstanding write is silently skipped.
 *
 * Cancel/deadline before a transaction prevents it. Once a page transaction has
 * begun, finish its existing bounded protocol and adoption before returning the
 * cancel/timeout and actual durable sector count. Neither condition fabricates
 * a rollback. A failed transaction consumes the lease, fences this owner and
 * retains all transaction/work buffers until fresh recovery/hardware reset as
 * required by source quarantine. No automatic retry or publisher reset exists.
 * IO/work and all inputs remain exclusive and disjoint for their full lifetime.
 * After known-idle retirement, open may bind a higher-epoch freshly recovered
 * mount and NEW all3 lease. Every new retained view must be disjoint from this
 * owner's old state/work before those buffers can be reused. Same-epoch reopen
 * and every reopen after unknown completion refuse. This is not a namespace
 * recovery or lease-rotation implementation; those owners run independently.
 * ZERO once at hardware reset. No allocator rotation, GC, close, Boot state,
 * ordinary ATA/USB caller or physical write qualification is supplied here. */
bool ln_n58_wal_io_open(struct ln_n58_wal_io *io,struct ln_n58_wal_mount *mount,
    struct ln_n58_wal_publish *live,struct ln_n58_wal_io_work *work);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* After ordinary publication and full metadata reclaim, the physical owner
 * must prove that no DATA unit changed since the recovered inventory. */
bool ln_n58_wal_io_open_folded(struct ln_n58_wal_io *,struct ln_n58_wal_mount *,
    struct ln_n58_wal_publish *,struct ln_n58_wal_io_work *,struct ln_n58_wal_baseline *,unsigned minimum);
#endif
bool ln_n58_wal_io_start(struct ln_n58_wal_io *io,enum ln_n58_wal_io_op op,
    uint64_t sector,unsigned sectors,uint8_t *buffer,uint32_t now,uint32_t timeout_us);
/* Conservative remaining page commits in this lease at a retired boundary,
 * bounded by HEAD space, sequence range and DATA space with one whole reserve.
 * A request crossing a4KiB boundary needs two. Start refuses an insufficient
 * tail BEFORE accepting the request, so its owner can recover/rotate first. */
unsigned ln_n58_wal_io_write_pages(struct ln_n58_wal_io *io);
/* One aligned run consumes one HEAD. A small request crossing a physical
 * page boundary can consume two. The public one-HEAD-per-page budget remains
 * the conservative credit for callers that may split a request. */
bool ln_n58_wal_io_write_fits(struct ln_n58_wal_io *io,uint64_t sector,unsigned sectors);
/* Remaining ordinary DATA writes, excluding HEAD capacity. */
unsigned ln_n58_wal_io_data_pages(struct ln_n58_wal_io *io);
unsigned ln_n58_wal_io_census_pages(const struct ln_n58_wal_data *);
struct ln_n58_wal_reclaim;
/* Internal raw-owner handoff at a retired, adopted HEAD. Incorporate exact
 * publication and erase receipts into the prior full inventory. Copy retained
 * BASE/HEAD into mount-owned storage before the publisher can be reused.
 * Only the physical owner can install the next callback epoch. A failed
 * checkpoint is terminal for this session; never resume partially moved work. */
#ifdef LN_N58_OS_PUBLICATION_SOURCE
bool ln_n58_wal_io_group_settle(struct ln_n58_wal_io *,const struct ln_n58_wal_reclaim *,
    const struct ln_n58_wal_reclaim *,const struct ln_n58_wal_baseline *);
bool ln_n58_wal_io_group_checkpoint(struct ln_n58_wal_io *,const struct ln_n58_wal_reclaim *,
    const struct ln_n58_wal_reclaim *,uint32_t next,const struct ln_n58_wal_baseline *folded,bool verified_reclaim);
#endif
bool ln_n58_wal_io_checkpoint(struct ln_n58_wal_io *,const struct ln_n58_wal_reclaim *metadata,
    const struct ln_n58_wal_reclaim *data,uint32_t next_epoch);
/* Read-only observation of the exact admitted Root retained by this owner.
 * Cold Root admission keeps its original epoch across typed warm handoffs.
 * Check every current mount/source/publication binding and the complete saved
 * Root fields/digest. This neither relabels a scan nor grants a new lifetime. */
bool ln_n58_wal_io_root_current(struct ln_n58_wal_io *,
    const struct ln_n58_recovery_root_scan *,uint32_t source_epoch);
/* CPU-buffer separation check for an adapter before accepting its own buffer.
 * Requires the same current idle owner and grants no physical operation. */
bool ln_n58_wal_io_buffer_available(struct ln_n58_wal_io *io,const void *buffer,unsigned bytes);
void ln_n58_wal_io_cancel(struct ln_n58_wal_io *io);
void ln_n58_wal_io_poll(struct ln_n58_wal_io *io,uint32_t now);
bool ln_n58_wal_io_take(struct ln_n58_wal_io *io,struct ln_n58_wal_io_result *result);
#endif
