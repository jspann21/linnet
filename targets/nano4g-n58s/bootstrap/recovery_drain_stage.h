#ifndef LINNET_N58_RECOVERY_DRAIN_STAGE_H
#define LINNET_N58_RECOVERY_DRAIN_STAGE_H
#include "native_wal_publish.h"
#define LN_N58_DRAIN_STAGE_PAGES 13u
struct ln_n58_drain_stage_target {uint32_t ce,block;};
struct ln_n58_drain_stage_page {uint32_t ce,row;};
struct ln_n58_drain_stage_plan {
 uint32_t physical_bytes,blocks,targets,pages;
 struct ln_n58_drain_stage_target target[4];
 struct ln_n58_drain_stage_page page[LN_N58_DRAIN_STAGE_PAGES];
 uint8_t encoded_sha256[32],plan_sha256[32];
};
struct ln_n58_drain_stage_work {_Alignas(32) uint8_t raw[4352];};
enum ln_n58_drain_stage_phase {LN_N58_DST_SCAN=1,LN_N58_DST_ERASE,LN_N58_DST_BLANK,
 LN_N58_DST_EMPTY,LN_N58_DST_PROGRAM,LN_N58_DST_VERIFY,LN_N58_DST_REVERIFY,LN_N58_DST_IDLE,LN_N58_DST_DONE,LN_N58_DST_FAILED};
struct ln_n58_drain_stage {
 const struct ln_n58_drain_stage_plan *plan;const uint8_t *encoded;
 struct ln_n58_wal_writer *writer;struct ln_n58_drain_stage_work *work;
 uint8_t descriptor_sha256[32];
 uint32_t epoch,phase,error,target,page,record,deadline;
 bool started,active,complete,unsafe_latched,can_rebuild,all_exact,adopted;
};
/* Runs one stock metadata stage under a separately admitted NAND owner. The native
 * owner MUST independently bind this exact typed fixed stage to all3 DRAIN
 * plan replicas and the same source epoch, quarantine retired/R/source/VFL
 * seeds, and supply a writer restricted to ONLY the retained target tuples.
 * can_rebuild is that owner's fresh independent-source AND fixed-stage
 * ownership/lineage proof. Foreign valid records refuse before this engine.
 * It is never USB input.
 * Complete stage adoption scans EVERY physical page twice and requires exact
 * pristine expected records and FF elsewhere. Any incomplete/torn/holey stage
 * is freshly WHOLE erased before writing, only with independent source proof.
 * Full raw FF after a cut never grants append/reprogram permission. A valid
 * VFL replica may already affect discovery; caller handles that exact stage.
 * All expected bytes remain retained/hash-checked. One I/O per poll, each new
 * record gets FF/program/two full pristine readbacks, final idle before DONE.
 * Known failure consumes this epoch; unknown completion quarantines all owners
 * until reset. No retry/retarget in this session. ZERO only at hardware reset.
 */
bool ln_n58_drain_stage_begin(struct ln_n58_drain_stage *,const struct ln_n58_drain_stage_plan *,
 const uint8_t *encoded,struct ln_n58_wal_writer *,struct ln_n58_drain_stage_work *,
 bool can_rebuild,uint32_t now,uint32_t timeout_us);
bool ln_n58_drain_stage_poll(struct ln_n58_drain_stage *,uint32_t now);
#endif
