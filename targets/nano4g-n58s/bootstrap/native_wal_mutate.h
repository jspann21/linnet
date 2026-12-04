#ifndef LINNET_N58_NATIVE_WAL_MUTATE_H
#define LINNET_N58_NATIVE_WAL_MUTATE_H
#include "native_wal_publish.h"
#include "native_wal_limits.h"
struct ln_n58_wal_mutate_work {
    _Alignas(32) uint8_t encoded[4352],readback[4352],head[4096],lease[4096],body[2052];
    struct ln_n58_wal_baseline_work baseline;
    struct ln_n58_wal_data_unit units[80];
};
struct ln_n58_wal_mutate_plan { uint32_t lpn,sequence,unit,page; };
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
#define LN_N58_OS_MUTATION_GRANT 1
struct ln_n58_wal_mutate_target {
    uint32_t row;
    uint8_t ce,parity;
    uint16_t reserved;
};
/* Derived only after normal current-inventory validation, full BASE decode,
 * canonical lease validation and complete transaction planning. This single
 * transaction may use only these DATA and HEAD locations and coding profiles. */
struct ln_n58_wal_mutate_grant {
    const struct ln_n58_wal_mutate *self,*previous;
    const struct ln_n58_wal_publish *live;
    const struct ln_n58_wal_mutate_work *work;
    const struct ln_n58_wal_data *data;
    const struct ln_n58_wal_writer *writer;
    const struct ln_n58_recovery_pins *pins;
    const uint8_t *payload,*snapshot;
    struct ln_n58_wal_writer io;
    struct ln_n58_recovery_source source;
    struct ln_n58_wal_lease lease;
    uint32_t epoch,generation,pages,physical_bytes,parts;
    struct ln_n58_wal_mutate_target data_target[LN_N58_WAL_RUN_PAGES],head_target[3];
    struct ln_n58_wal_mutate_plan plan[LN_N58_WAL_RUN_PAGES];
    uint8_t payload_page_sha256[LN_N58_WAL_RUN_PAGES][32],payload_sha256[32],head_sha256[32];
    uint8_t plan_sha256[32],previous_sha256[32],lease_sha256[32],policy_sha256[32];
    uint8_t baseline_view_sha256[32],baseline_work_sha256[32];
    uint8_t pins_sha256[32];
};
#endif
struct ln_n58_wal_mutate {
    struct ln_n58_wal_publish *live;
    struct ln_n58_wal_mutate_work *work;
    const uint8_t *payload;
    struct ln_n58_wal_baseline base;
    uint8_t payload_sha256[32],encoded_sha256[32],head_sha256[32];
    uint8_t previous_sha256[32],plan_sha256[32];
    uint32_t pages,at;
    struct ln_n58_wal_mutate_plan plan[LN_N58_WAL_RUN_PAGES];
    const struct ln_n58_wal_mutate *previous;
    uint32_t epoch,lpn,sequence,unit,page,phase,error,member,verified,generation;
    bool active,complete,unsafe_latched,head_phase,adopted;
#ifdef LN_N58_OS_MUTATION_GRANT
    struct ln_n58_wal_mutate_grant grant;
    uint8_t grant_sha256[32],frame_sha256[32];
    uint8_t first_head_receipt[32];
#endif
};
/* Bounded first mutation of a freshly published live lease. Caller supplies
 * one complete4096-byte COW page at a MEDIA-relative internal-page index. A
 *512-byte service must first preserve the other seven sectors through reads.
 * Internal firmware/translation sectors are never writable through this API.
 *
 * Derive target only from the completed physical data inventory and new BASE;
 * preserve all actual append high waters, exclude unreadable units, never reuse
 * orphan pages, and remove old membership only for the same logical page.
 * Private B1 data gets full physical readback+idle BEFORE FIRST B3 head. At
 * most one BCH-corrected bit is allowed only when the entire corrected page
 * equals the SHA-fenced encoded source; HEAD readback remains pristine. The complete
 * canonical generation1 head is written/read back in ALL3 lease members, then
 * final idle precedes complete. No live data is erased or reclaimed. Source
 * payload/encoded bytes/full lease BASE are fenced. A successful completion
 * must be adopted into the exact mutable native data inventory before reads,
 * acknowledgment or continuation. Subsequent full HEADs carry monotonically
 * increasing generations and complete overlay state within the same lease.
 * A repeated first-begin, failed attempt or ambiguous DMA cannot reuse this
 * lease's counter; failure/exhaustion requires fresh recovery and a NEW lease.
 *
 * Same native frozen writer/source/admission prerequisites as lease publisher;
 * controller binding is separately gated; no startup/USB mutation caller exists.
 * No batch DATA transactions, bad-block retirement/GC/merge,
 * persistent Boot/close, normal write gate or system qualification is supplied.
 * ZERO once at reset, disjoint exclusive buffers, one operation per step.
 * Partial state never reports complete. Unknown completion quarantines every
 * source/work buffer until reset. Known failures consume the live lease too. */
bool ln_n58_wal_mutate_begin(struct ln_n58_wal_mutate *mutation,
    struct ln_n58_wal_publish *live,uint32_t media_page,const uint8_t payload[4096],
    struct ln_n58_wal_mutate_work *work);
bool ln_n58_wal_mutate_step(struct ln_n58_wal_mutate *mutation,uint32_t epoch);
/* Adopt only this exact all3 HEAD+idle completion into its native mutable data
 * inventory. Payload/index/unit/body are cross-checked before any view change.
 * The completed state/work remain retained until the next adopted head. */
bool ln_n58_wal_mutate_adopt(struct ln_n58_wal_mutate *mutation,struct ln_n58_wal_data *data);
/* Same lease continuation after the exact previous completion was adopted.
 * Never clear mutation_started or reuse a generation. Alternate two disjoint
 * state/work allocations; only the superseded allocation may be reused.
 * A new full HEAD occupies the next tail row in each of the three members.
 * Exhaustion/failure/uncertainty requires recovery and a new lease. */
bool ln_n58_wal_mutate_continue(struct ln_n58_wal_mutate *mutation,
    const struct ln_n58_wal_mutate *previous,uint32_t media_page,
    const uint8_t payload[4096],struct ln_n58_wal_mutate_work *work);
/* Native512-byte service preparation, one physical page per transaction.
 * Accept1..8 sectors contained in ONE MEDIA-relative4096-byte page. A partial
 * replacement first reads/verifies that whole current page, preserving all
 * other sectors; a complete8-sector replacement needs no old page read.
 * The caller retains a disjoint4096-byte payload buffer through complete and
 * adoption. Source sectors are copied before begin returns and may then be
 * released. A failed preparation grants no ACK or retry; inspect the source
 * quarantine/error state. This API performs at most one physical read and no
 * program; the existing mutate_step owns DATA/HEAD publication and barriers.
 * It has the same native lease/admission requirements and no USB/OS caller. */
bool ln_n58_wal_mutate_begin512(struct ln_n58_wal_mutate *mutation,
    struct ln_n58_wal_publish *live,struct ln_n58_wal_data *data,uint64_t sector,unsigned sectors,
    const uint8_t *source,uint8_t payload[4096],struct ln_n58_wal_mutate_work *work);
bool ln_n58_wal_mutate_continue512(struct ln_n58_wal_mutate *mutation,
    const struct ln_n58_wal_mutate *previous,struct ln_n58_wal_data *data,uint64_t sector,unsigned sectors,
    const uint8_t *source,uint8_t payload[4096],struct ln_n58_wal_mutate_work *work);
/* Aligned complete pages: all DATA and idle precede one all3 HEAD. Source
 * remains immutable through completion and adoption. No partial-page API. */
bool ln_n58_wal_mutate_begin_many(struct ln_n58_wal_mutate *,struct ln_n58_wal_publish *,
    uint32_t media_page,const uint8_t *payload,unsigned pages,struct ln_n58_wal_mutate_work *);
bool ln_n58_wal_mutate_continue_many(struct ln_n58_wal_mutate *,const struct ln_n58_wal_mutate *,
    uint32_t media_page,const uint8_t *payload,unsigned pages,struct ln_n58_wal_mutate_work *);
/* Exclusive internal fresh-lease owner only: bounded unique MEDIA-relative
 * complete-page afterimages, in the same order as payload. Preserves every
 * unrelated LPN and commits all DATA before the first complete HEAD; all3
 * verified HEADs and idle precede completion. The existing wire grammar is
 * unchanged. A cut may select the first valid new HEAD before the all3 ACK.
 * No ordinary block/FAT flush or host success follows from private staging.
 * Retain immutable inputs through begin; copied plan/payload then remain
 * retained through completion. Retire the writer and independently recover
 * the full namespace before exposing the result. No mutate_adopt/continuation
 * integration, USB caller, filesystem relocation or write grant is supplied. */
bool ln_n58_wal_mutate_begin_scatter(struct ln_n58_wal_mutate *,struct ln_n58_wal_publish *,
    const uint32_t *media_pages,const uint8_t *payload,unsigned pages,struct ln_n58_wal_mutate_work *);

#endif
