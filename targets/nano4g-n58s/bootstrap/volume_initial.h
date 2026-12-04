#ifndef LINNET_N58_VOLUME_INITIAL_H
#define LINNET_N58_VOLUME_INITIAL_H
#include "volume_checkpoint.h"
struct ln_n58_wal_mount;
/* Candidate initial/no-quorum physical reconstruction. Requires the completed
 * native mount's explicit INITIAL/schema2 eligibility and its SAME clean raw
 * source. Close that source before handing the existing uncached scratch to
 * legacy discovery. Fresh READID/VFL/control/factory discovery must match the
 * original evidence; skip ONLY the exact INIT-owned free virtual blocks during
 * endpoint reconstruction. Scan every page of all other original free units
 * for physical FF. Never synthesize a fresh free-audit/admission record for the
 * private pool. Any failure refuses and retains the session until reset.
 *
 * Explicit INITIAL_REPLAY_CANDIDATE+RAW_SOURCE_CANDIDATE+WAL_BASELINE_CANDIDATE
 * and both audit macros only; otherwise false/0. The gated native recovery
 * Boot invokes it; no ordinary startup or direct USB caller supplies its mount.
 * No write grant or new DMA region. Poll through ln_n58_volume_poll; keep all original
 * controllers untouched. The old mount/source is retired after successful
 * handover. Actual Root/INS2/R/backups/admission and all-owner freeze/pins are
 * independently mandatory; host diagnostic objects cannot supply them. */
bool ln_n58_volume_initial_begin(struct ln_n58_wal_mount *mount);
/* Same strictly read-only original-state reconstruction after an INITIAL
 * first lease has been recovered. Selected lease/BASE/HEAD/DATA eligibility is
 * checked natively; no ACTIVE replay is allowed. A previously released audit
 * may be repeated only with the identical Root/context and a newer raw epoch.
 * This is preparation for rollback, never a pool-erasure or Apple grant. */
bool ln_n58_volume_initial_rollback_begin(struct ln_n58_wal_mount *mount);
/* After pool dissolution, freshly recover the same INITIAL namespace as EMPTY
 * and repeat original reconstruction. This variant reads every page of the
 * ENTIRE original free pool, including INIT; no private-unit FF skip remains.
 * The previous native pool claim must match this source epoch. Completion is
 * still read-only: exact legacy FAT/R verification and explicit historical
 * checkpoint release precede close_claim below. */
bool ln_n58_volume_initial_close_begin(struct ln_n58_wal_mount *mount);
/* Original read-only audit for a recovered first lease under a partial INITIAL
 * Root mirror. No HEAD/DATA commit or ACTIVE replay. This is solely preparation
 * for same-digest Root replication, never pool cleanup or Apple admission. */
bool ln_n58_volume_initial_repair_begin(struct ln_n58_wal_mount *mount);
/* Nonzero only after exact original MAP2 equality plus the remaining-pool scan.
 * This is a mapper RAM epoch, distinct from Root/raw-source epochs. */
uint32_t ln_n58_volume_initial_epoch(void);
unsigned ln_n58_volume_initial_checkpoint(uint32_t epoch,const struct ln_n58_wal_policy *policy,
    const uint8_t init[4096],const struct ln_n58_recovery_pins *pins,
    struct ln_n58_wal_baseline_work *work,uint8_t *out,unsigned capacity);
/* Native one-reference-per-poll preservation before the first writable BASE.
 * Count/read require the exact original mapper and existing checkpoint. Reads
 * are ordered, two complete independently decoded observations, and use only
 * existing DMA scratch. Finish binds the complete captured stream digest and
 * unchanged original checkpoint, validates the new full BASE in disjoint scratch,
 * then replaces that same checkpoint and its retained digest. This never changes
 * original control pages, grants writes or provides ACTIVE close/Apple entry. */
unsigned ln_n58_volume_initial_reference_count(uint32_t epoch);
bool ln_n58_volume_initial_reference_read(uint32_t epoch,unsigned index,uint8_t out[4112]);
unsigned ln_n58_volume_initial_references_finish(uint32_t epoch,const struct ln_n58_wal_policy *policy,
    const uint8_t init[4096],const struct ln_n58_recovery_pins *pins,
    struct ln_n58_wal_baseline_work *work,uint8_t *scratch,unsigned capacity);
/* Explicit successful handover, distinct from abort. Require the exact full
 * historical BASE just produced by this live mapper, unchanged SHA and final
 * original-state equality while controller/DMA are idle. Retire mapper/cache
 * and permit a new independently admitted raw-source lifetime. The old mapper
 * cannot restart; any failure continues to hold it. New source/Root/namespace
 * admission and a new three-copy lease remain mandatory before writes. */
bool ln_n58_volume_initial_release(uint32_t epoch,const uint8_t *baseline,unsigned bytes);
/* Native-only single-use pool cleanup claim after the rollback audit's exact
 * historical BASE handover. Requires identical retained INITIAL Root/context,
 * unmodified audited mapper facts and checkpoint bytes, and the immediately
 * next raw-source epoch. This grants no target list, NAND callback or Apple
 * entry; the native pool owner separately binds the fresh all3 Root/map/INIT,
 * executing R, pins and exact FAT/R proof. No USB command invokes this helper. */
bool ln_n58_volume_initial_pool_claim(uint32_t raw_epoch,const struct ln_n58_journal_root *root,
    const uint8_t init[4096]);
/* Single-use Root-close preparation after close_begin's strict full-pool
 * reconstruction and checkpoint release. Same unchanged INITIAL Root/context,
 * known-idle next source epoch and retained native proof rules as pool_claim.
 * This confers no arbitrary Root bytes, boot mutation or Apple entry. */
bool ln_n58_volume_initial_close_claim(uint32_t raw_epoch,const struct ln_n58_journal_root *root,
    const uint8_t init[4096]);
#endif
