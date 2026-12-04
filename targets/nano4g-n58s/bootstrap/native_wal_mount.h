#ifndef LINNET_N58_NATIVE_WAL_MOUNT_H
#define LINNET_N58_NATIVE_WAL_MOUNT_H
#include "native_wal_data.h"
#include "native_wal_heads.h"
#include "recovery_root_scan.h"
enum ln_n58_wal_mount_phase {
    LN_N58_WAL_MOUNT_LEASES=1,LN_N58_WAL_MOUNT_BASE=2,LN_N58_WAL_MOUNT_HEADS=3,
    LN_N58_WAL_MOUNT_DECODE=4,LN_N58_WAL_MOUNT_DATA=5,LN_N58_WAL_MOUNT_READY=6,
    LN_N58_WAL_MOUNT_RECOVERY_ONLY=7,LN_N58_WAL_MOUNT_FAILED=8
};
struct ln_n58_wal_mount_work {
    struct ln_n58_wal_policy policy;
    struct ln_n58_wal_scan leases;
    struct ln_n58_wal_snapshot snapshot;
    struct ln_n58_wal_heads heads;
    struct ln_n58_recovery_pins pins;
    struct ln_n58_wal_baseline baseline;
    struct ln_n58_wal_baseline_work baseline_work;
    struct ln_n58_wal_data data;
    struct ln_n58_wal_data_work data_work;
    struct ln_n58_wal_data_entry index[LN_N58_WAL_DATA_SLOTS];
    uint8_t blob[LN_N58_WAL_SNAPSHOT_MAX],head[4096];
    _Alignas(32) uint8_t raw[4352],decoded[4096];
    union {uint8_t projection[4096],fragment[LN_N58_WAL_SNAPSHOT_DATA];} scratch;
};
struct ln_n58_wal_mount {
    const struct ln_n58_recovery_root_scan *root;
    const uint8_t *init,*map;
    struct ln_n58_recovery_source *source;
    struct ln_n58_wal_mount_work *work;
    uint8_t root_sha256[32];
    /* Nonzero only for a continued ACTIVE media session. The original
     * physical Root scan retains its own epoch and cannot admit Boot or GC. */
    uint32_t root_admission_epoch;
    uint32_t epoch,phase,error,map_bytes,physical_bytes,corrected_bits;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    uint32_t retained_blank[3],blank_verified_epoch;
    uint8_t blank_census_sha256[32];
#endif
    bool active,complete,ready,unsafe_latched;
};
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Retrieve the blank-unit evidence sealed when the last lease scan finished. */
bool ln_n58_wal_mount_blank_units(const struct ln_n58_wal_mount *,uint32_t blank[3]);
#endif
/* Native read-only composition: selected OPEN Root4 -> exact INIT/R map ->
 * complete physical NativeWAL namespace -> exact selected BASE -> highest head
 * -> complete baseline/overlay grammar -> committed DATA inventory/media reads.
 * Pins are derived internally from the exact Root-bound map, not caller denysets.
 * Native owner FIRST independently authenticates installed INS2/executing R,
 * fresh physical Root/member/prefix/geometry/VFL/factory/backup admission and
 * freezes every controller/media owner. No diagnostic/host records may supply
 * these inputs. CPU scratch is not a DMA lease; the read callback must stage
 * through its admitted uncached controller allocation and return exact bytes.
 *
 * One poll issues at most one physical read. Every metadata page is classified
 * through whole media BCH and protected B2/B3/B4 tags before pure readers see it.
 * EMPTY/orphan-only namespaces finish RECOVERY_ONLY, NEVER strict FAT or Apple.
 * INITIAL reconstruction has its separately gated native volume_initial owner;
 * DRAIN execution remains unimplemented. READY
 * is read-only state resolution, not a new lease, data repair, health/boot/image
 * admission, execution, write/erase permission or ordinary installation gate.
 * ZERO once at reset, strict source/root epoch, exclusive immutable inputs/work.
 * Unknown DMA quarantines source/work until hardware reset. Work fits the
 * existing1MiB recovery workspace bound; no absolute allocation is granted here. */
bool ln_n58_wal_mount_begin(struct ln_n58_wal_mount *mount,
    const struct ln_n58_recovery_root_scan *root,const uint8_t init[4096],
    const uint8_t *map,unsigned map_bytes,struct ln_n58_recovery_source *source,
    struct ln_n58_wal_mount_work *work);
bool ln_n58_wal_mount_poll(struct ln_n58_wal_mount *mount,uint32_t epoch);
/* Eligibility only, after complete no-quorum inventory. Historical replay is
 * allowed solely by explicit OWN1 INITIAL and schema2 evidence. ACTIVE, old
 * candidates, partial scans and uncertain sources never receive this grant.
 * Caller still must reconstruct and verify exact original legacy state while
 * excluding only the authenticated INIT pool. No fallback bytes or writes. */
bool ln_n58_wal_mount_original_replay(struct ln_n58_wal_mount *mount,uint32_t epoch);
/* Read-only rollback audit eligibility for an INITIAL mount whose first lease
 * already exists. Requires original BASE, no committed DATA or HEAD and exact
 * all3-pristine Root/map/INIT. This never permits ordinary legacy reads or
 * Apple entry: the native owner must freshly reconstruct original MAP2 and
 * verify every remaining free page, then dissolve the private pool and close
 * Root before releasing ownership. ACTIVE is always refused. */
bool ln_n58_wal_mount_initial_rollback(struct ln_n58_wal_mount *mount,uint32_t epoch);
/* Same original BASE/no HEAD/no committed DATA audit eligibility for repairing
 * a partial/corrected INITIAL Root mirror. It grants only original read-only
 * reconstruction; it never acknowledges data or selects a previous Root. */
bool ln_n58_wal_mount_initial_repair(struct ln_n58_wal_mount *mount,uint32_t epoch);
/* Eligibility for INITIAL -> ACTIVE after a fresh recovered first lease,
 * including a cold restart. Require pristine all3 lease AND complete BASE
 * replicas, original state, no HEAD, no DATA or consumed DATA row, and no
 * retirement/unreadable domain. This is CPU proof only; a native owner must
 * still admit/freeze hardware and publish/re-inventory all3 ACTIVE Roots. */
bool ln_n58_wal_mount_initial_activation(struct ln_n58_wal_mount *mount,uint32_t epoch);
/* Same original all3 BASE/lease proof, but permit a partial/corrected selected
 * ACTIVE Root after interrupted activation. Exact-head repair eligibility
 * only; no new semantic Root, DATA/HEAD or original-state replay permission. */
bool ln_n58_wal_mount_active_repair(struct ln_n58_wal_mount *mount,uint32_t epoch);
/* Separate same-head ACTIVE Root mirror repair after media mutations. Requires
 * a complete fresh namespace/data inventory, pristine all3 selected BASE/lease
 * and (when present) all3 highest HEAD copies. It permits restoring only the
 * exact selected Root digest, never INITIAL replay, an older Root, Boot/slot
 * changes, new media writes or image/health acknowledgement. Physical prefix,
 * map/INIT and controller barriers remain the native repair owner's job. */
bool ln_n58_wal_mount_active_root_repair(struct ln_n58_wal_mount *mount,uint32_t epoch);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Read-only eligibility for the relocation owner's single metadata checkpoint.
 * A fresh STABLE Root and lease must be pristine on all three members. All
 * three BASE copies must be complete with exactly one corrected replica. The
 * selected namespace must have no damage, unreadable pages, HEAD or live DATA.
 * The owner still checks capture identity, targets and the replacement BASE
 * before publishing a lease. Root publication requires a new pristine mount. */
bool ln_n58_wal_mount_merge_source(struct ln_n58_wal_mount *,uint32_t epoch);
bool ln_n58_wal_mount_metadata_checkpoint(struct ln_n58_wal_mount *mount,uint32_t epoch);
#endif
/* Same complete pristine WAL/BASE/HEAD/DATA proof under a selected ACTIVE
 * boot-tail GC INTENT. Read-only recovery eligibility for its separate native
 * collector. Does not admit ordinary media IO/Boot mutations, authorize an
 * erase or repair missing non-victim Root/map/INIT copies. All other normal
 * callers continue to require STABLE through active_root_repair above. */
bool ln_n58_wal_mount_root_gc_recovery(struct ln_n58_wal_mount *,uint32_t epoch);
bool ln_n58_wal_mount_read512(struct ln_n58_wal_mount *mount,uint32_t epoch,
    uint64_t media_sector,uint8_t destination[512]);
#endif
