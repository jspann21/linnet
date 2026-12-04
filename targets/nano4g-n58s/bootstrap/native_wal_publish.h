#ifndef LINNET_N58_NATIVE_WAL_PUBLISH_H
#define LINNET_N58_NATIVE_WAL_PUBLISH_H
#include "native_wal_data.h"
#include "native_wal_heads.h"
struct ln_n58_wal_writer {
    struct ln_n58_recovery_source *source;
    enum ln_n58_recovery_read_result (*program)(void *context,unsigned ce,uint32_t row,
        const uint8_t *raw,unsigned physical_bytes);
    enum ln_n58_recovery_read_result (*idle)(void *context);
    enum ln_n58_recovery_read_result (*erase)(void *context,unsigned ce,unsigned physical_block);
    uint32_t consumed_epoch;
    bool frozen,active,unsafe_latched;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    bool data_readback_corrected;
    uint32_t readback_units[3],readback_inverse[3];
#endif
};
enum ln_n58_wal_publish_phase {
    LN_N58_WAL_PUBLISH_EMPTY=1,LN_N58_WAL_PUBLISH_PROGRAM=2,LN_N58_WAL_PUBLISH_VERIFY=3,
    LN_N58_WAL_PUBLISH_BASE_IDLE=4,LN_N58_WAL_PUBLISH_FINAL_IDLE=5,
    LN_N58_WAL_PUBLISH_DONE=6,LN_N58_WAL_PUBLISH_FAILED=7
};
struct ln_n58_wal_publish_work {
    _Alignas(32) uint8_t frame[4096],encoded[4352],readback[4352];
    struct ln_n58_wal_baseline_work baseline;
};
struct ln_n58_wal_mutate;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
#define LN_N58_OS_PUBLICATION_SOURCE 1
struct ln_n58_wal_publication_source {
    const struct ln_n58_wal_publish *self;
    const struct ln_n58_wal_publish_work *work;
    const struct ln_n58_wal_data *data;
    const struct ln_n58_wal_writer *writer;
    const struct ln_n58_recovery_source *source;
    void *context;
    enum ln_n58_recovery_read_result (*read)(void *,unsigned,uint32_t,uint8_t *,unsigned);
    enum ln_n58_recovery_read_result (*program)(void *,unsigned,uint32_t,const uint8_t *,unsigned);
    enum ln_n58_recovery_read_result (*idle)(void *);
    enum ln_n58_recovery_read_result (*erase)(void *,unsigned,unsigned);
    const uint8_t *snapshot;
    struct ln_n58_wal_lease lease;
    uint32_t epoch,parts,physical_bytes;
    uint8_t policy_sha256[32],lease_sha256[32],parity[3];
    uint8_t fragment[LN_N58_WAL_SNAPSHOT_PARTS][32];
};
#endif
struct ln_n58_wal_publish {
    struct ln_n58_wal_policy policy;
    struct ln_n58_wal_lease lease;
    const struct ln_n58_wal_data *data;
    struct ln_n58_wal_writer *writer;
    struct ln_n58_wal_publish_work *work;
    uint8_t *snapshot;
    uint8_t lease_sha256[32],encoded_sha256[32];
    uint32_t epoch,phase,error,member,index,parts,physical_bytes,verified_base[3],verified_leases;
    bool active,complete,unsafe_latched,lease_phase,mutation_started,reclamation_started,data_reclamation_started;
    /* Native continuation cursor. Only a completed all3 transaction followed
     * by typed view adoption advances it. A failed attempt consumes the lease. */
    const struct ln_n58_wal_mutate *head_owner,*pending_head;
    uint8_t head_sha256[32];
    uint32_t head_generation;
    bool head_failed,baseline_merged;
    uint8_t failed_phase; /* Native phase before a terminal callback failure. */
    /* Across BOTH reclaim attempts and every pause: at most one BASE replica
     * may need correction. This is never a pristine-copy or retirement mask. */
    uint32_t reclaim_corrected_members;
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    bool adopted_merge;
    uint32_t allocator_epoch; /* Verified erased frontiers on this merged lease. */
    struct ln_n58_wal_publication_source publication_source;
    uint8_t source_sha256[32],prepared_sha256[32];
#endif
};
#ifdef LN_N58_OS_PUBLICATION_SOURCE
/* CPU-only diagnostic check of the immutable published lease/policy binding.
 * No source callback, ownership change, write admission or retry is supplied. */
bool ln_n58_wal_publish_lease_current(const struct ln_n58_wal_publish *p);
bool ln_n58_wal_publish_resume_merge(struct ln_n58_wal_publish *);
#endif
/* Native callback execution of a NEW NativeWAL lease, not a physical admission
 * API. The flagged recovery Boot connects INITIAL metadata publication through
 * the same-epoch volume_raw_source controller binding. No ordinary/USB caller
 * is connected. The native owner must
 * independently admit Root4/INIT/pins/geometry/Apple backups, freeze ALL owners
 * and supply these exact current physical inventories and controller callbacks.
 * source is the SAME exclusive source used by completed data recovery. Program
 * callback stages CPU bytes into its admitted DMA lease; IDLE means completed
 * known idle, FAILED means known idle failure, anything else quarantines until
 * reset. No callback may alter retained inputs/work besides readback destination.
 *
 * Fold the exact selected highest-head overlay into a complete new BASE. For
 * EMPTY/ORPHANS, only unchanged initial BASE with zero native membership is
 * allowed; special legacy reconstruction/admission is still the owner's job.
 * Reserve maxANY lease+1, including single-copy orphans. Carry monotone retired
 * units and add the one newly unreadable unit from combined lease/BASE/head
 * reads. Never reuse returned retired units; require seven nonretired metadata
 * domains for repeated rotation reserve. Choose three fully
 * blank metadata units outside active group/retirement/R pins. No erase or GC
 * is implemented: lack of three blank units is explicit refusal. All3 BASE
 * fragments get full raw readback and an idle barrier BEFORE FIRST lease.
 * All3 lease copies get full raw readback+idle before complete. Every target
 * page gets fresh full physical FF proof before program. Private BCH tags are
 * B4 for fragments and B2 for leases; raw comparisons require pristine copies.
 *
 * One step performs one physical operation, preserving foreground scheduling.
 * Source epoch is consumed once even on failure; retry requires a fresh full
 * namespace inventory/new epoch and maxANY reservation. ZERO publisher/writer
 * once at reset. All buffers exclusively retained/disjoint; snapshot capacity
 * is the existing251648-byte bound. Failure leaves partial bytes, never a grant.
 * This does not implement data mutation, head publication/ACK, allocator/GC,
 * VFL/bad retirement, persistent Boot, close or Apple recovery qualification. */
bool ln_n58_wal_publish_begin(struct ln_n58_wal_publish *publisher,
    const struct ln_n58_wal_scan *leases,const struct ln_n58_wal_heads *heads,
    const struct ln_n58_wal_data *data,struct ln_n58_wal_writer *writer,
    uint8_t *snapshot,unsigned capacity,struct ln_n58_wal_publish_work *work);
struct ln_n58_wal_merge_copy;
/* Typed continuation of a completely copied, twice-read-back closed group.
 * The exact prepared proposal, source/epoch and selected parent namespace are
 * retained. No arbitrary proposed BASE is accepted. Requires pristine all3
 * parent lease/HEAD and a fresh timeout check; transfers the copy's exclusive
 * writer exactly once. Publication still executes all3 BASE then all3 lease
 * barriers. Completion requires fresh physical recovery before ordinary IO,
 * mutation or reclaim: the old DATA index no longer describes the new map.
 * Snapshot may take over the exact proposal allocation without copying; any
 * other overlap is refused. Retain that immutable allocation through recovery.
 * This callback layer grants no new physical controller targets. */
bool ln_n58_wal_publish_merge_begin(struct ln_n58_wal_publish *,
    const struct ln_n58_wal_scan *,const struct ln_n58_wal_heads *,
    struct ln_n58_wal_merge_copy *,uint8_t *snapshot,unsigned capacity,
    struct ln_n58_wal_publish_work *,uint32_t now);
bool ln_n58_wal_publish_step(struct ln_n58_wal_publish *publisher,uint32_t epoch);
#endif
