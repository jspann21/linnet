#ifndef LINNET_N58_VOLUME_RAW_SOURCE_H
#define LINNET_N58_VOLUME_RAW_SOURCE_H
#include "recovery_load.h"
struct ln_n58_wal_mount;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
struct ln_n58_wal_reclaim;
bool ln_n58_volume_raw_reclaim_matches(const struct ln_n58_wal_reclaim *);
#ifdef LINNET_IMAGE_OS
struct ln_n58_wal_merge_copy;
struct ln_n58_wal_publish;
struct ln_n58_wal_data;
bool ln_n58_volume_raw_finish_merge(struct ln_n58_wal_mount *,struct ln_n58_wal_publish *,
    const struct ln_n58_wal_merge_copy *,struct ln_n58_wal_data *);
/* Read-only evidence from the retained writer. The masks use the current
 * mount's metadata and DATA unit order. */
bool ln_n58_volume_raw_recheck_units(const struct ln_n58_wal_mount *,const struct ln_n58_wal_merge_copy *,
    bool since_census,uint32_t blank_metadata[3],uint32_t changed_data[3]);
#endif
#endif
/* Last direct DATA/metadata program or erase attempt, diagnostic only.
 * Words: operation(1 program/2 erase), CE, physical row, backend status.
 * Reading this snapshot never calls NAND or changes the owner. */
void ln_n58_volume_raw_write_diagnostics(uint32_t out[4]);
/* Executing native OS only. Exact early proof is independently checked inside
 * the publisher. The HAL must first freeze/drain data and derive real readiness;
 * no USB caller or caller-supplied readiness mask exists on this interface. */
bool ln_n58_volume_raw_boot_healthy_begin(struct ln_n58_wal_mount *mount);
bool ln_n58_volume_raw_boot_healthy_poll(struct ln_n58_wal_mount *mount);
bool ln_n58_volume_raw_boot_healthy_complete(struct ln_n58_wal_mount *mount,uint8_t digest[32]);
/* Read-only native physical source, using the EXISTING mapper's admitted
 * uncached raw DMA allocation while its legacy mapper is OFF. Fresh READID on
 * all4 CEs must match every expected12-byte ID and discovered geometry. This
 * does not authenticate the expected Root, prove VFL/factory/backups/pins or
 * grant program/erase. Those remain independent native recovery admission.
 * The read callback sends no program, erase or feature-setting command. The existing
 * READID path resets each NAND chip ONLY after the initial known-idle exclusive
 * claim. Uncertain ownership never permits another identification/reset.
 *
 * Explicit LINNET_N58_RAW_SOURCE_CANDIDATE + FTL/FREE-audit builds, or the
 * separately gated BOOT_RAW_SOURCE_CANDIDATE before ordinary FAT startup only;
 * ordinary builds return false. The native recovery candidate uses this source;
 * no USB command supplies its ownership. Every successful callback
 * stages into the existing .dram.volume raw buffer, then CPU-copies exactly
 * physical_bytes to a disjoint destination. No new DMA region is allocated.
 * All legacy mapper entry/read paths remain excluded while the source owns it.
 * Any uncertain command/DMA completion quarantines source AND shared scratch
 * until hardware reset. No close/reopen hides it. Constructor's expected facts
 * are native-owned/frozen; caller retains source until close/reset. */
bool ln_n58_volume_raw_source_open(struct ln_n58_recovery_source *source,
    const struct ln_n58_journal_root *expected,uint32_t epoch);
bool ln_n58_volume_raw_source_close(struct ln_n58_recovery_source *source);
struct ln_n58_drain_controller_work;
bool ln_n58_volume_raw_drain_controller_begin(struct ln_n58_recovery_source *,
    struct ln_n58_drain_controller_work *);
bool ln_n58_volume_raw_drain_controller_poll(struct ln_n58_drain_controller_work *,
    uint32_t now,bool *finished);
struct ln_n58_wal_writer;
struct ln_n58_wal_mount;
/* Bind the NativeWAL controller callbacks to this SAME physical source/epoch.
 * NAND_WRITE_CANDIDATE + RAW_SOURCE + FTL/free audits only. The native caller
 * independently admits executing R/INS2, fresh VFL/factory/Apple recovery,
 * all-owner freeze/pins and the complete current WAL/data inventory FIRST.
 * This function checks the selected all3-pristine INITIAL OPEN Root, exact
 * schema2 INIT and map, and derives its own immutable INIT block list and
 * whole-R deny set.
 * Known-read torn/old tail records consume space; they cannot replace the
 * highest selected all3-pristine Root or its independently verified map/INIT.
 * Any unreadable namespace still refuses; no prior Root is selected as fallback.
 * It is callback wiring, not a substitute for physical admission or a lease.
 * writer initially names source, is frozen/inactive, and has no callbacks.
 * Retain all inputs disjoint and immutable until unbind. A completed pin set
 * cannot change to another map/mount in this hardware lifetime.
 *
 * The existing publisher consumes the source epoch before callbacks may run.
 * Metadata/data publication and reclamation retain their own lease/barriers.
 * Failure consumes mutation permission in this source lifetime; uncertainty
 * quarantines source, writer and scratch until reset. Unbind requires idle,
 * inactive owners; it neither closes Root/WAL nor releases recovery pins.
 * INITIAL permits only B2/B4 metadata programming and metadata reclamation;
 * it cannot program DATA or commit heads. ACTIVE binding below requires a
 * complete same-source recovered mount. Its DATA block list comes from the
 * current validated BASE/HEAD inventory, excluding newly merged baseline groups
 * and admitting only its returned free groups; metadata remains INIT-owned.
 * The first-lease recovery Boot candidate
 * invokes INITIAL binding after its original-state audit and fresh namespace
 * inventory. No ordinary startup or USB command invokes either binding. */
bool ln_n58_volume_raw_writer_bind(struct ln_n58_recovery_source *source,
    struct ln_n58_wal_writer *writer,const struct ln_n58_recovery_root_scan *head,
    const uint8_t init[4096],const uint8_t *map,unsigned map_bytes);
bool ln_n58_volume_raw_writer_bind_mount(struct ln_n58_recovery_source *source,
    struct ln_n58_wal_writer *writer,const struct ln_n58_wal_mount *mount);
struct ln_n58_wal_merge_copy;
/* Separate closed-group compaction grant over a freshly recovered ACTIVE
 * mount. Before copy begins, retain this zeroed copy object and the complete
 * mount. Only its exact current PROGRAM page/CE/row/buffer/LPN/USN may use41;
 * B1 data writes and every erase are refused. After its one-shot typed publisher
 * handoff, only B2/B4 metadata publication is allowed. Unbind and fresh recovery
 * are mandatory before any ordinary mutation/reclamation. No USB caller. */
bool ln_n58_volume_raw_merge_bind(struct ln_n58_recovery_source *,
    struct ln_n58_wal_writer *,const struct ln_n58_wal_mount *,struct ln_n58_wal_merge_copy *);
struct ln_n58_root_rebuild;
/* Separate secondary boot-block reconstruction grant. Retain a zeroed typed
 * rebuild owner and a fresh ACTIVE INTENT/WAL mount. Its begin() must separately
 * authenticate both surviving Apple prefixes before erase. Only its current
 * victim/phase/row/exact encoded buffer is writable; primary, other secondaries,
 * DATA and ordinary metadata writes are refused. This is private callback
 * wiring, never a USB erase/program command or GC completion acknowledgement. */
bool ln_n58_volume_raw_root_rebuild_bind(struct ln_n58_recovery_source *,
    struct ln_n58_wal_writer *,struct ln_n58_wal_mount *,struct ln_n58_root_rebuild *);
struct ln_n58_closed_root_authority;
struct ln_n58_root_rebuild_work;
bool ln_n58_volume_raw_closed_rebuild_bind(struct ln_n58_recovery_source *,
    struct ln_n58_wal_writer *,const struct ln_n58_closed_root_authority *,struct ln_n58_root_rebuild *,
    struct ln_n58_root_rebuild_work *);
enum ln_n58_native_root_gc_operation {
    LN_N58_NATIVE_ROOT_GC_INTENT=1,LN_N58_NATIVE_ROOT_GC_REPAIR,LN_N58_NATIVE_ROOT_GC_CLOSE
};
struct ln_n58_recovery_region;
struct ln_n58_recovery_scan;
struct ln_n58_context_scan;
/* Typed native boot-tail maintenance only. Fresh full WAL/DATA recovery and
 * exclusive physical ownership precede admission. INTENT preserves all Boot/
 * slots/media state; REPAIR republishes the highest INTENT to both non-victims;
 * CLOSE independently inventories and audits the restored victim. This owner
 * can append secondary tail records only. It cannot erase, restore a prefix,
 * write DATA, enter Apple, or declare ordinary writable admission. Both complete
 * physical inventories and final idle precede success. The caller then closes
 * this source, advances its epoch, and independently recovers the new namespace.
 * No USB-supplied Root, checkpoint, target or mask is accepted. */
bool ln_n58_volume_raw_root_gc_begin(struct ln_n58_wal_mount *,const struct ln_n58_recovery_installation *,
    const struct ln_n58_recovery_region *,const struct ln_n58_recovery_scan *,
    const struct ln_n58_context_scan *,unsigned operation);
bool ln_n58_volume_raw_root_gc_poll(struct ln_n58_wal_mount *);
bool ln_n58_volume_raw_root_gc_complete(struct ln_n58_wal_mount *,uint8_t sha256[32]);
bool ln_n58_volume_raw_closed_gc_begin(const struct ln_n58_closed_root_authority *,unsigned operation);
bool ln_n58_volume_raw_closed_gc_poll(const struct ln_n58_closed_root_authority *);
bool ln_n58_volume_raw_closed_gc_complete(const struct ln_n58_closed_root_authority *,uint8_t sha256[32]);
bool ln_n58_volume_raw_writer_unbind(struct ln_n58_wal_writer *writer);
struct ln_n58_wal_io;
struct ln_n58_wal_reclaim;
/* Renew only a fully retired ordinary ACTIVE WAL owner on this exclusive
 * physical claim. Old callback cookies expire. The original hardware/Root
 * evidence and controller target allowlist stay bound to this source. */
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
struct ln_n58_wal_baseline;
bool ln_n58_volume_raw_group_normalize(struct ln_n58_wal_io *,const struct ln_n58_wal_reclaim *,
    const struct ln_n58_wal_reclaim *,const struct ln_n58_wal_baseline *);
bool ln_n58_volume_raw_group_renew(struct ln_n58_wal_io *,const struct ln_n58_wal_reclaim *,
    const struct ln_n58_wal_reclaim *,struct ln_n58_wal_merge_copy *,const struct ln_n58_wal_baseline *,const uint32_t rechecked[3]);
#endif
bool ln_n58_volume_raw_writer_renew(struct ln_n58_wal_io *,const struct ln_n58_wal_reclaim *metadata,
    const struct ln_n58_wal_reclaim *data);
/* Native recovered INITIAL -> ACTIVE owner. Derives the exact next Root from
 * the actual pristine all3 first-lease/BASE mount. Fresh full Boot/prefix/map/
 * INIT inventory precedes append-only ACTIVE copies; another complete fresh
 * inventory and idle precede completion. A cold partial first ACTIVE head can
 * repair its missing/corrected copies at the SAME generation. After media
 * mutation, this separately requires complete fresh DATA recovery and pristine
 * all3 selected BASE/lease/highest HEAD copies; it never restores original media.
 * No host Root/rows,
 * erase, DATA grant or USB caller. The mount/source remain exclusive until
 * completion/failure. */
bool ln_n58_volume_raw_activate_begin(struct ln_n58_wal_mount *mount);
bool ln_n58_volume_raw_activate_poll(struct ln_n58_wal_mount *mount);
bool ln_n58_volume_raw_activate_complete(struct ln_n58_wal_mount *mount);
struct ln_n58_wal_update;
/* Publish only a typed, fully readback-verified and retired inactive-slot
 * staging result. FIRST close/unbind its media controller and independently
 * recover the namespace under a new source epoch. This owner requires the same
 * exact expected ACTIVE Root, fresh pristine all3 namespace and complete DATA,
 * then repeats all Boot/prefix/map/INIT barriers before append-only OFFER
 * publication. It re-inventories all3 resulting copies before completion.
 * No host Root, rows, masks, erase, attempt/healthy ACK or execution grant.
 * All staging inputs stay exclusive/immutable through completion or reset. */
bool ln_n58_volume_raw_update_begin(struct ln_n58_wal_mount *mount,struct ln_n58_wal_update *update);
bool ln_n58_volume_raw_update_poll(struct ln_n58_wal_mount *mount,struct ln_n58_wal_update *update);
bool ln_n58_volume_raw_update_complete(struct ln_n58_wal_mount *mount,struct ln_n58_wal_update *update);
/* Separate Boot-after-reset transition from the actual recovered pending
 * attempt. No host slot, valid-image mask, readiness or Root bytes are accepted.
 * Requires the same fresh pristine namespace/controller admission as OFFER.
 * Publishes the shared Boot RESET result at all3 tails and re-inventories it;
 * completion returns its exact digest for another independent native remount.
 * It clears the unconfirmed candidate, preserves confirmed/image/media state,
 * and supplies no image selection/entry or healthy acknowledgement. */
bool ln_n58_volume_raw_boot_reset_begin(struct ln_n58_wal_mount *mount);
bool ln_n58_volume_raw_boot_reset_poll(struct ln_n58_wal_mount *mount);
bool ln_n58_volume_raw_boot_reset_complete(struct ln_n58_wal_mount *mount,uint8_t digest[32]);
struct ln_n58_wal_boot;
/* Typed independently read/validated/retired image owner only; no host slot or
 * validity mask. Full source prefix/map/INIT inventory and pristine all3
 * BASE/lease/HEAD precede append-only ATTEMPT publication. Completion requires
 * another complete inventory and idle; caller still freshly recovers before
 * entry. This does not execute an image or acknowledge OS readiness. */
bool ln_n58_volume_raw_boot_attempt_begin(struct ln_n58_wal_mount *,struct ln_n58_wal_boot *);
bool ln_n58_volume_raw_boot_attempt_poll(struct ln_n58_wal_mount *,struct ln_n58_wal_boot *);
bool ln_n58_volume_raw_boot_attempt_complete(struct ln_n58_wal_mount *,struct ln_n58_wal_boot *,uint8_t digest[32]);
/* Separate INITIAL-close boot-tail publication. Requires a freshly bound
 * INITIAL writer after native strict full-pool original reconstruction,
 * exact legacy FAT/R verification and close_claim. Only the canonical next
 * CLOSED clone is generated; no caller supplies Root bytes or target rows.
 * First prepare consumes the source epoch, retains writer/source active, and
 * returns the exact canonical Root for independent inventory/readback. Each
 * member may be attempted once in its freshly scanned append row. No erase,
 * primary access, OS/Boot change, ACTIVE close or generic Root API is granted.
 * After all3 publication+idle, the caller must independently re-inventory the
 * complete boot namespace and require scan_closed before any Apple handoff. */
bool ln_n58_volume_raw_initial_close_prepare(struct ln_n58_wal_writer *writer,uint8_t canonical[4096]);
enum ln_n58_recovery_read_result ln_n58_volume_raw_initial_close_member(struct ln_n58_wal_writer *writer,unsigned member);
/* Internal exclusive scratch handover. Cookie is a native static owner identity,
 * never a host token. These helpers confer no hardware identity or write grant. */
bool ln_n58_volume_raw_claim(const void *cookie);
bool ln_n58_volume_raw_release(const void *cookie);
void ln_n58_volume_raw_quarantine(const void *cookie);
uint32_t ln_n58_volume_raw_read(const void *cookie,unsigned ce,uint32_t row,
    unsigned physical_bytes,uint8_t *destination);
/* Internal physical bridge for the separately admitted native writer binding.
 * Requires NAND_WRITE_CANDIDATE plus RAW_SOURCE and full FTL/free audits. No
 * read callback, USB command or ordinary build invokes these helpers.
 * The native caller must FIRST admit OPEN Root/INIT, all-owner pins, recovery,
 * allocation and its exact write/erase lease. A raw scratch claim alone grants
 * none of those. Retain disjoint CPU encoded bytes through completion.
 *
 * Only the current cookie may borrow the existing uncached mapper TX/RX
 * scratch with the mapper OFF. ALL boot blocks zero are excluded. The physical
 * backend rechecks IDs/geometry and performs complete independent verification.
 * A failed backend call fences further mutations in this raw-owner lifetime;
 * unknown completion retains/quarantines buffers until hardware reset. Known
 * failure may still be read before release and fresh recovery/new source epoch.
 * Return codes match nand_write.h, with6 for uncertain shared DMA ownership.
 * These helpers supply no namespace admission, FTL flush or durable ACK. */
uint32_t ln_n58_volume_raw_program(const void *cookie,unsigned ce,uint32_t row,
    unsigned physical_bytes,const uint8_t *encoded);
/* Private DATA bridge only; caller has already proved exact native DATA target.
 * Never use for Root/Boot, VFL, BASE, lease or HEAD publication. */
uint32_t ln_n58_volume_raw_program_data(const void *cookie,unsigned ce,uint32_t row,
    unsigned physical_bytes,unsigned parity,const uint8_t *encoded);

uint32_t ln_n58_volume_raw_erase(const void *cookie,unsigned ce,unsigned block,
    unsigned physical_bytes);
/* Internal bridge ONLY for the native typed INITIAL-close owner above. Exact
 * Boot-BCH bytes and live all3-inventory append rows are generated there.
 * Reuses admitted TX/RX scratch; secondary boot tails only, no erase/primary. */
uint32_t ln_n58_volume_raw_close_program(const void *cookie,unsigned ce,unsigned page,
    unsigned physical_bytes,const uint8_t *encoded);
/* Same private physical bridge for typed recovered-Root publication. */
uint32_t ln_n58_volume_raw_boot_program(const void *cookie,unsigned ce,unsigned page,
    unsigned physical_bytes,const uint8_t *encoded);
/* Separate internal bridges for the typed INTENT victim reconstruction owner.
 * Only secondary block0; the primary is excluded even through these helpers.
 * Phase/row/buffer/epoch and authenticated-prefix admission stay in that owner. */
uint32_t ln_n58_volume_raw_rebuild_program(const void *cookie,unsigned ce,unsigned page,
    unsigned physical_bytes,const uint8_t *encoded);
uint32_t ln_n58_volume_raw_rebuild_erase(const void *cookie,unsigned ce,unsigned physical_bytes);
#endif
