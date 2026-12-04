#ifndef LINNET_N58_NATIVE_WAL_MERGE_H
#define LINNET_N58_NATIVE_WAL_MERGE_H
#include "native_wal_data.h"
#include "native_wal_publish.h"
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
#include "boot/include/sha256.h"
#define LN_N58_WAL_REPLACE_BYTES (512u*4096u)
#endif
struct ln_n58_wal_merge_work {
    struct ln_n58_wal_baseline_work baseline;
    struct ln_n58_wal_data_unit units[LN_N58_WAL_UNITS];
    uint16_t free_blocks[20],released[19],physical[4];
    union {
        uint8_t overlay[2052];
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        /* Used only while choosing a group. Proposal encoding then owns overlay. */
        struct { uint16_t logical, pages; } refill[LN_N58_WAL_UNITS];
#endif
    };
};
/* CPU-only next BASE proposal for one complete 512-page virtual erase group.
 * Source is a complete exclusive native DATA inventory. Destination must be a
 * whole, physically empty, current free DATA group; neither its source base nor
 * any released log may intersect immutable R pins or metadata/controller pools.
 * The producer removes that group's old overlay/log winners, swaps the baseline
 * reservation and returns old physical groups as consumed/uncommitted DATA.
 * They are NOT erased or immediately reusable: a new all3 BASE/lease adoption,
 * fresh independent DATA inventory and ordinary reclaim proofs must precede it.
 *
 * This function DOES NOT COPY, READ BACK OR PROGRAM THE 512 DESTINATION PAGES.
 * The native copy owner must bind this exact source/epoch/view, preserve
 * every winning payload (including outside MEDIA), physically initialize any
 * proved never-observed holes and verify the entire new closed group BEFORE
 * publishing this proposal. Never publish it merely because encoding passed.
 * It supplies no source write grant, publication/ACK, VFL shadow, pinned-group
 * relocation, Apple close, USB entry or ordinary full-capacity admission.
 * All inputs/work/output exclusively retained and disjoint; failed output is
 * scratch and must be discarded. The private recovery copy owner is its only
 * runtime caller. */
unsigned ln_n58_wal_merge_propose(const struct ln_n58_wal_data *source,
    unsigned logical_block,unsigned destination_virtual_block,
    struct ln_n58_wal_merge_work *work,uint8_t *out,unsigned capacity);
/* CPU selection of a non-pinned logical group with committed native winners
 * and a whole empty destination. Uses proposal work as scratch, produces no
 * proposal/copy/grant. Prefer the group containing the most native winners;
 * counters saturate at255 solely for bounded priority, not for membership. */
bool ln_n58_wal_merge_choose(const struct ln_n58_wal_data *,struct ln_n58_wal_merge_work *,
    unsigned *logical,unsigned *target);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Prefer groups that empty whole DATA units during an ordinary mounted refill. */
bool ln_n58_wal_merge_refill_choose(const struct ln_n58_wal_data *,struct ln_n58_wal_merge_work *,
    unsigned *logical,unsigned *target);
#endif
/* Separate proposal for copying a logical group whose former baseline/log
 * intersects immutable recovery pages. Every such OLD whole group stays
 * pinned and unallocated, even after it appears in the new free inventory.
 * It is never returned to DATA or erased. Root/R-map/pins stay unchanged.
 * At least two whole DATA groups must remain after the exchange. This bounds
 * capacity loss by the original recovery groups rather than blocking all
 * future writes to logical pages that share a recovery group. No pin release,
 * relocation, Root change, copy/program or ordinary admission is supplied. */
unsigned ln_n58_wal_merge_preserving_pins_propose(const struct ln_n58_wal_data *,unsigned logical,unsigned target,
    struct ln_n58_wal_merge_work *,uint8_t *out,unsigned capacity);
bool ln_n58_wal_merge_preserving_pins_choose(const struct ln_n58_wal_data *,struct ln_n58_wal_merge_work *,
    unsigned *logical,unsigned *target);
/* Separate CPU selection for a full flush after DATA candidates are exhausted.
 * Includes every validated legacy descriptor, even one with no live pages.
 * Existing reservation, physical ownership and pin checks remain mandatory;
 * selection supplies no copy/program/publication or erase authority. */
bool ln_n58_wal_merge_legacy_choose(const struct ln_n58_wal_data *,struct ln_n58_wal_merge_work *,
    unsigned *logical,unsigned *target);
bool ln_n58_wal_merge_legacy_preserving_pins_choose(const struct ln_n58_wal_data *,struct ln_n58_wal_merge_work *,
    unsigned *logical,unsigned *target);
enum ln_n58_wal_merge_phase {LN_N58_MERGE_READ=1,LN_N58_MERGE_EMPTY,LN_N58_MERGE_PROGRAM,
    LN_N58_MERGE_VERIFY,LN_N58_MERGE_REVERIFY,LN_N58_MERGE_IDLE,LN_N58_MERGE_READY,LN_N58_MERGE_FAILED};
struct ln_n58_wal_merge_copy_work {
    struct ln_n58_wal_merge_work proposal;
    _Alignas(32) uint8_t payload[4096],encoded[4352],raw[4352];
#ifdef LN_N58_WAL_REPLACE_BYTES
    struct {
        const struct ln_n58_wal_merge_copy *owner;
        const uint8_t *input;
        uint32_t epoch,logical,target,sequence;
        uint16_t destination[4];
        uint8_t expected[32],proposal[32];
    } replacement;
    struct ln_sha256 replacement_readback;
    uint8_t replacement_sha256[32];
#endif
};
enum ln_n58_wal_merge_fault_detail {
    LN_N58_MERGE_DETAIL_NONE=0,LN_N58_MERGE_DETAIL_SOURCE_DECODE=1,
    LN_N58_MERGE_DETAIL_SOURCE_METADATA=2,LN_N58_MERGE_DETAIL_DESTINATION_ENCODE=3,
    LN_N58_MERGE_DETAIL_ENCODED_DIGEST=4
};
struct ln_n58_wal_merge_copy {
    const struct ln_n58_wal_data *data;
    struct ln_n58_wal_writer *writer;
    struct ln_n58_wal_merge_copy_work *work;
    const uint8_t *proposal;
    uint8_t base_sha256[32],overlay_sha256[32],proposal_sha256[32],encoded_sha256[32];
    uint16_t destination[4];
    uint32_t epoch,logical,target,sequence,bytes,page,phase,error,physical_bytes,deadline;
    bool started,active,complete,canceled,unsafe_latched,handed_off,preserves_recovery_pins;
    /* Failure observation only; does not change error, admission or retry. */
    uint32_t fault_detail;
#ifdef LN_N58_WAL_REPLACE_BYTES
    const uint8_t *replacement_input;
    uint8_t replacement_binding[32];
#endif
};
/* Bounded callback copy component only, not controller/merge publication
 * admission. A native owner must independently bind a writer that permits ONLY
 * these proved empty destination pages and exact legacy closed-page metadata.
 * The existing ordinary B1 writer intentionally refuses that operation.
 * The private recovery coordinator uses its separately scoped closed-copy
 * controller binding; ordinary DATA binding continues to refuse41.
 *
 * One physical read/program/idle per poll. Full winning payloads are preserved;
 * a missing original base may initialize zero ONLY after no historical/log/native
 * winner and a fresh complete physical FF read. Every destination page needs a
 * fresh FF read, program and two independently verified physical readbacks
 * before advancing. Each DATA readback permits at most one BCH correction and
 * must then equal the complete retained encoded page, including unused spare.
 * Begin consumes a fresh source epoch once; the writer must not already have
 * consumed that epoch. READY holds source/writer exclusively active, and prepares a separately
 * owned new BASE/lease publication; it never adopts the new map or erases old
 * data. Cancellation/known failure consumes the writer's write admission and
 * requires fresh recovery. Uncertain DMA holds all owners until hardware reset.
 * Proposal/output/work remain retained, disjoint and immutable through handoff. */
bool ln_n58_wal_merge_copy_begin(struct ln_n58_wal_merge_copy *,const struct ln_n58_wal_data *,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *,
    struct ln_n58_wal_merge_copy_work *,uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout_us);
/* Same physical copy/barriers, using the separately typed pin-preserving BASE
 * proposal above. Only the new empty destination is writable. */
bool ln_n58_wal_merge_copy_preserving_pins_begin(struct ln_n58_wal_merge_copy *,const struct ln_n58_wal_data *,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *,
    struct ln_n58_wal_merge_copy_work *,uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout_us);
#ifdef LN_N58_WAL_REPLACE_BYTES
bool ln_n58_wal_merge_replace_target(const struct ln_n58_wal_data *,unsigned logical,unsigned *target,bool *preserve_pins);
/* The owner holds the complete contiguous CPU input through BASE/LEASE publication. */
bool ln_n58_wal_merge_copy_replace_begin(struct ln_n58_wal_merge_copy *,const struct ln_n58_wal_data *,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *,struct ln_n58_wal_merge_copy_work *,
    uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout_us,const uint8_t *payload,
    unsigned payload_bytes,const uint8_t expected_sha256[32],bool preserve_pins);
bool ln_n58_wal_merge_replacement_verified(const struct ln_n58_wal_merge_copy *,const uint8_t expected_sha256[32]);
#endif
bool ln_n58_wal_merge_copy_poll(struct ln_n58_wal_merge_copy *,uint32_t now);
void ln_n58_wal_merge_copy_cancel(struct ln_n58_wal_merge_copy *);
bool ln_n58_wal_merge_copy_prepared(const struct ln_n58_wal_merge_copy *);
#endif
