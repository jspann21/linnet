#ifndef LINNET_N58_NATIVE_WAL_RECLAIM_H
#define LINNET_N58_NATIVE_WAL_RECLAIM_H
#include "native_wal_publish.h"
enum ln_n58_wal_reclaim_phase {
    LN_N58_WAL_RECLAIM_PREFIX=1,LN_N58_WAL_RECLAIM_BARRIER=2,
    LN_N58_WAL_RECLAIM_ERASE=3,LN_N58_WAL_RECLAIM_FF=4,
    LN_N58_WAL_RECLAIM_FINAL_IDLE=5,LN_N58_WAL_RECLAIM_DONE=6,LN_N58_WAL_RECLAIM_FAILED=7
};
struct ln_n58_wal_reclaim_work {
    _Alignas(32) uint8_t frame[4096],encoded[4352],readback[4352];
    /* First known-idle raw mismatch, retained before any subsequent read. */
    _Alignas(32) uint8_t first_expected[4352],first_actual[4352];
    /* BCH mutates scratch only; original readback remains available for C3. */
    _Alignas(32) uint8_t corrected[4352],decoded[4096];
};
struct ln_n58_wal_reclaim_prefix {
    const struct ln_n58_wal_publish *live;
    const struct ln_n58_recovery_source *source;
    const struct ln_n58_wal_reclaim_work *work;
    const uint8_t *snapshot;
    uint32_t epoch,member,index,ce,row,physical_bytes,snapshot_bytes,parity;
    uint8_t lease_sha256[32],frame_sha256[32],encoded_sha256[32];
    bool valid;
};
struct ln_n58_wal_reclaim {
    struct ln_n58_wal_publish *live;
    struct ln_n58_wal_reclaim_work *work;
    struct ln_n58_wal_unit tuple[80];
    uint32_t epoch,phase,error,member,index,victim,page,erased,verified,units,victims[3];
    bool active,complete,unsafe_latched,data_mode,paused;
    uint32_t prefix_samples,prefix_matches,prefix_mismatches;
    uint32_t first_ce,first_row,first_member,first_index,first_bytes,first_difference;
    bool first_mismatch_valid;
    uint32_t prefix_corrected_samples,prefix_corrected_bits;
    /* One tuple's immutable expected bytes across its independent reads.
     * Invalidated on page advance; never a physical read/erase/credit proof. */
    struct ln_n58_wal_reclaim_prefix prefix_cache;
};
/* Metadata-only reclamation AFTER a new lease's all3 BASE/lease+idle barrier,
 * before its first data mutation.
 * Freshly reread all three complete encoded BASE/lease prefixes, requiring
 * TWO CONSECUTIVE independently decoded full physical matches and idle before
 * FIRST erase. Lease pages and two complete BASE replicas stay pristine. Only
 * one BASE replica across all fragments, pauses and both reclaim attempts may
 * have at most TWO corrected bits per page. The actual decoder must report
 * SNAPSHOT and reproduce BOTH the regenerated frame and every encoded physical
 * byte, including tags/parity/spare. Corrected pages are never labeled pristine.
 * Initial program verification and FF checks remain strictly raw. At most one
 * other known-idle mismatch and four samples total per page remain allowed.
 * First raw expected/actual evidence survives all subsequent reads/decoding.
 * Failed/uncertain callbacks are never resampled. Victims
 * are ONLY consumed known-readable INIT metadata units from the exact prior
 * namespace inventory whose maxANY+1 produced this live lease. Active group,
 * retired/unreadable units, data units, boot block0 and whole-R pins are excluded.
 * Three current copies supersede every visible older/orphan lease before any
 * victim is touched. No semantic write or old data source is reclaimed here.
 *
 * One step issues one operation. Erase completion alone never creates a blank
 * unit: all128 full physical pages must read FF, followed by final idle. A cut
 * during erase requires fresh complete inventory and a new lease before reuse;
 * remaining/torn bytes consume space or count against the one-new-unreadable
 * metadata-domain bound beyond the selected monotone retirement set. No
 * legacy/FAT fallback follows an error. No bad-block
 * retirement is invented. An unreadable victim is skipped, never erased.
 *
 * Native frozen writer/admission requirements are unchanged. The controller
 * binding is separately gated; no startup/USB reclamation caller is connected.
 * Fresh allocation still needs a NEW full
 * namespace inventory after this operation; complete is not a reusable blank
 * claim, release of INIT ownership, close/Apple admission or durable OS ACK.
 * ZERO once at reset, exclusive/disjoint buffers, uncertain DMA quarantines.
 * The live lease consumes at most one reclamation attempt, including failures. */
bool ln_n58_wal_reclaim_begin(struct ln_n58_wal_reclaim *reclaim,
    struct ln_n58_wal_publish *live,const struct ln_n58_wal_scan *prior,
    struct ln_n58_wal_reclaim_work *work);
/* Separate DATA-unit reclamation, under the same fresh all3 BASE/lease prefix
 * readback and idle barrier. Only whole units with ZERO committed membership
 * in that carried state, positive actual physical high water and no unreadable
 * pages are candidates. No live data is copied, relocated, discarded or erased.
 * Erase+all128 full FF reads+idle still do not reset old logical append bounds:
 * a fresh full data scan and NEW all3 BASE/lease must record allocator reset
 * before reuse. Metadata and data reclamation each get one attempt per lease,
 * both before its first mutation. No cross-role target or boot/private metadata
 * is included. Full data evacuation/FTL merge and bad retirement remain absent. */
bool ln_n58_wal_reclaim_data_begin(struct ln_n58_wal_reclaim *reclaim,
    struct ln_n58_wal_publish *live,struct ln_n58_wal_reclaim_work *work);
#ifdef LN_N58_OS_PUBLICATION_SOURCE
bool ln_n58_wal_reclaim_group_data_begin(struct ln_n58_wal_reclaim *reclaim,
    struct ln_n58_wal_publish *live,const struct ln_n58_wal_reclaim *metadata,
    struct ln_n58_wal_reclaim_work *work);
#endif
bool ln_n58_wal_reclaim_step(struct ln_n58_wal_reclaim *reclaim,uint32_t epoch);
/* A metadata-only attempt admitted before the first mutation may lend back
 * the known-idle physical writer between its synchronous steps. Victims are
 * fixed old metadata units, disjoint from all current BASE/lease/HEAD and DATA
 * pages. No erased domain is allocatable until every FF read and final idle.
 * Cancel a paused attempt only when abandoning the inventory for cold recovery. */
bool ln_n58_wal_reclaim_pause(struct ln_n58_wal_reclaim *);
bool ln_n58_wal_reclaim_background_step(struct ln_n58_wal_reclaim *);
bool ln_n58_wal_reclaim_abandon(struct ln_n58_wal_reclaim *);
/* Worst-case complete metadata work per available HEAD slot. Pure calculation;
 * no operation/authority. Includes all four prefix samples, every selected
 * whole-unit erase and all128 FF reads, and both idle barriers. */
unsigned ln_n58_wal_reclaim_write_budget(const struct ln_n58_wal_reclaim *);
#endif
