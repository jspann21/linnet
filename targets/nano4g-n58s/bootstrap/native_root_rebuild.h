#ifndef LINNET_N58_NATIVE_ROOT_REBUILD_H
#define LINNET_N58_NATIVE_ROOT_REBUILD_H
#include "native_root_gc.h"
#include "native_wal_publish.h"
enum ln_n58_root_rebuild_phase {
    LN_N58_ROOT_REBUILD_CACHE=1,LN_N58_ROOT_REBUILD_PROBE,LN_N58_ROOT_REBUILD_ERASE,
    LN_N58_ROOT_REBUILD_ERASE_VERIFY,LN_N58_ROOT_REBUILD_PREPARE,LN_N58_ROOT_REBUILD_EMPTY,
    LN_N58_ROOT_REBUILD_PROGRAM,LN_N58_ROOT_REBUILD_VERIFY,LN_N58_ROOT_REBUILD_REVERIFY,
    LN_N58_ROOT_REBUILD_IDLE,LN_N58_ROOT_REBUILD_DONE,LN_N58_ROOT_REBUILD_FAILED
};
struct ln_n58_root_rebuild_work {
    _Alignas(32) uint8_t raw[4352],encoded[4352],logical[1536];
    union {
        struct {uint8_t root[4096],projection[4096];};
        struct ln_n58_root_gc_work closed_proof;
    };
    uint8_t fragment[1404];
    struct ln_n58_recovery_checkpoint audit;
};
struct ln_n58_root_rebuild {
    struct ln_n58_wal_mount *mount;
    const struct ln_n58_closed_root_authority *closed;
    const struct ln_n58_recovery_region *region;
    const struct ln_n58_recovery_scan *maps;
    const struct ln_n58_context_scan *context;
    struct ln_n58_wal_writer *writer;
    struct ln_n58_root_rebuild_work *work;
    uint8_t *prefix;
    uint8_t root_sha256[32],apple_sha256[32],encoded_sha256[32];
    uint32_t epoch,deadline,phase,error,victim,ce,prefix_bytes,prefix_rows,total_rows;
    uint32_t physical_bytes,row,cache_row,cache_pass,source_ce[2];
    bool started,active,complete,canceled,unsafe_latched,all_erased,audit_invalid,skipped;
};
/* Callback-only reconstruction of ONE boot-tail GC victim. No production
 * caller/controller write grant yet. Ordinary DATA writers refuse boot block0.
 * Fresh, independently frozen ACTIVE INTENT/WAL/DATA, both non-victim pristine
 * Roots/map/INIT and both Apple prefixes plus the primary precede begin. The
 * independently scoped writer may touch ONLY this victim's block0 and exact
 * current encoded row; no primary, DATA or other secondary erase is permitted.
 *
 * Read both surviving Apple images and compare every decoded byte; the full
 * exact image SHA must match before any erase. Scan every victim page first.
 * Reuse a fully restored pristine checkpoint, skip an already FF erase, or
 * rebuild only this victim. Fresh complete FF verification follows erase.
 * Restore Apple prefix, every R-map/INIT fragment, then the exact selected
 * INTENT checkpoint. Every program needs fresh full FF proof and TWO pristine
 * exact raw readbacks. One bounded physical callback per poll. Known failure or
 * cancel consumes writer admission; uncertain DMA retains every buffer until
 * reset. A successful final idle also retires this writer's mutation permission.
 *
 * DONE is NOT GC-close, ordinary startup or a host ACK. Unbind, freshly recover
 * all prefixes/Root/map/INIT and audit the actual victim before a separate all3
 * CLOSE publication. All inputs/cache/work retained, exclusive and disjoint.
 * Prefix is CPU storage for at least Root.apple_bytes, never a DMA allocation.
 * Zero state once at reset; source epoch can be consumed only once. */
bool ln_n58_root_rebuild_begin(struct ln_n58_root_rebuild *,const struct ln_n58_recovery_installation *,
    struct ln_n58_wal_mount *,const struct ln_n58_recovery_region *,const struct ln_n58_recovery_scan *,
    const struct ln_n58_context_scan *,struct ln_n58_wal_writer *,uint8_t *prefix,unsigned prefix_capacity,
    struct ln_n58_root_rebuild_work *,uint32_t now,uint32_t timeout_us);
/* Separate CLOSED INTENT owner. Rebuilds only Apple prefix and exact INTENT,
 * using the same victim/FF/two-readback barriers; no map/INIT/WAL is invented. */
bool ln_n58_root_rebuild_closed_begin(struct ln_n58_root_rebuild *,
    const struct ln_n58_closed_root_authority *,struct ln_n58_wal_writer *,
    uint8_t *prefix,unsigned prefix_capacity,struct ln_n58_root_rebuild_work *,
    uint32_t now,uint32_t timeout_us);
bool ln_n58_root_rebuild_poll(struct ln_n58_root_rebuild *,uint32_t now);
void ln_n58_root_rebuild_cancel(struct ln_n58_root_rebuild *);
#endif
