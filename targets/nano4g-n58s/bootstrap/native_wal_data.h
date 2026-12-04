#ifndef LINNET_N58_NATIVE_WAL_DATA_H
#define LINNET_N58_NATIVE_WAL_DATA_H
#include "native_wal_baseline.h"
#include "native_wal_limits.h"
#include "recovery_load.h"
#define LN_N58_WAL_DATA_TYPE 0xb1u
#define LN_N58_WAL_DATA_SLOTS (80u*128u)
struct ln_n58_wal_data_entry {uint32_t lpn,sequence;};
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
struct ln_n58_wal_read_run {
    const struct ln_n58_wal_data_entry *index;
    uint32_t epoch,overlay_sequence,first_lpn,pages,index_slots;
    uint8_t inventory[32];
    uint32_t sequence[LN_N58_WAL_RUN_PAGES];
    uint16_t slot_plus_one[LN_N58_WAL_RUN_PAGES];
    uint32_t crc;
};
#endif
struct ln_n58_wal_data_work {
    uint8_t raw[4352] __attribute__((aligned(32)));
    uint8_t data[4096];
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    struct ln_n58_wal_read_run read_run;
    /* Physical DATA scans own this scratch until all pages have been read.
     * Each completed unit bounds its observed sequences. The CRC covers the
     * ordered bounds under the current scan and index binding. */
    struct {uint32_t minimum,maximum;} sequence_range[80];
    uint32_t range_crc;
#endif
};
struct ln_n58_wal_data {
    const struct ln_n58_wal_baseline *base;
    const struct ln_n58_recovery_pins *pins;
    const uint8_t *init;
    struct ln_n58_wal_state_view overlay;
    struct ln_n58_recovery_source *source;
    struct ln_n58_wal_data_entry *entry;
    struct ln_n58_wal_data_work *work;
    struct ln_n58_wal_data_unit unit[80];
    uint8_t base_sha256[32],overlay_sha256[32],inventory_sha256[32];
    uint32_t epoch,next,slots,minimum,error,committed,corrected_bits;
    uint32_t high_water[80],physical_high_water[80],unreadable[3];
    uint32_t merge_pin_groups,merge_reserve_groups;
    uint32_t pin_scan_next,pin_scan_groups;
    bool active,complete,unsafe_latched,merge_full_budget;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    uint32_t retained_pages,retained_verified_epoch;
#ifdef LINNET_IMAGE_OS
    /* Sealed with the recovered index. Later payload reads can advance the
     * lifetime corrected_bits counter without changing this census. */
    uint32_t census_corrected_bits,corrected_units[3];
    struct {uint32_t bits,base_bits,units[3],check;} read_corrections;
#endif
#endif
};
/* Read-only recovery inventory over an independently selected, decoded BASE
 * and complete highest-head overlay. All input objects are exclusively retained
 * and immutable, including baseline's work/policy and the same admitted R pins.
 * INIT and the entire BASE/overlay are hash fenced. This is NOT Root/physical
 * admission, writer ownership, head repair, a new lease, flush or durable ACK.
 * Native owner supplies a freshly admitted physical read callback and RAM epoch.
 * ZERO state once at reset; one foreground step reads one complete physical page.
 * Each retired page also accounts a disjoint bounded slice of original pin
 * groups (at most 64 virtual blocks). Partial pin counts confer no readiness;
 * finish publishes them only after the existing full digest/INIT fences.
 * Every page of every data unit is inspected for consumed high water. Only
 * committed membership is decoded/adopted; plausible orphan metadata is ignored.
 * A committed missing/uncorrectable/wrong LPN/USN/type page fails recovery, never
 * exposes older baseline bytes. Idle failures outside membership mark an unsafe
 * allocator unit but do not lose unrelated committed data. Unknown DMA status
 * permanently quarantines source/work until reset. No controller reset is hidden.
 * Index requires overlay.units*128 entries (8 bytes each, maximum81920 bytes).
 * Partial entries/work have no validity until complete. All mutable buffers are
 * disjoint from one another and all retained inputs. No startup/USB caller yet. */
bool ln_n58_wal_data_begin(struct ln_n58_wal_data *scan,
    const struct ln_n58_wal_baseline *base,const struct ln_n58_recovery_pins *pins,
    const uint8_t init[4096],const uint8_t *overlay,unsigned overlay_bytes,
    struct ln_n58_recovery_source *source,uint32_t epoch,
    struct ln_n58_wal_data_entry *index,unsigned slots,struct ln_n58_wal_data_work *work);
bool ln_n58_wal_data_step(struct ln_n58_wal_data *scan,uint32_t epoch);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* Only the installed OS's exclusive same-C1 continuation supplies these
 * entries. The mount remains incomplete until its final independent fences. */
bool ln_n58_wal_data_retain(struct ln_n58_wal_data *,uint32_t epoch,
    const struct ln_n58_wal_data_entry *,unsigned physical_high_water);
#endif
bool ln_n58_wal_data_finish(struct ln_n58_wal_data *scan,uint32_t epoch);
/* CPU fingerprint over the complete ordered DATA index, allocator bounds,
 * unreadable domains and derived reserve, bound to this BASE/overlay pair.
 * Only cold finish and an all3 adopted mutation install its expected value. */
void ln_n58_wal_data_inventory_digest(const struct ln_n58_wal_data *,uint8_t sha256[32]);
bool ln_n58_wal_data_inventory_current(const struct ln_n58_wal_data *);
/* Only the admitted media window is exported, in512-byte sectors. FTL pages,
 * physical pages and future MSC logical blocks remain distinct. Reads verify
 * exact physical BCH/LPN/USN/type again, publishing destination only on success.
 * Corrected pages remain recovery-readable; no programming/retirement follows.
 * Under the exclusive immutable-source contract, no per-sector whole-BASE hash
 * is required. All input/index objects stay owned until the reader is retired. */
bool ln_n58_wal_data_read512(struct ln_n58_wal_data *scan,uint32_t epoch,
    uint64_t media_sector,uint8_t destination[512]);
/* One physical read and exact BCH/LPN/USN/type check for a complete
 * MEDIA-relative4096-byte page, including the latest adopted native overlay.
 * Destination stays untouched on failure. Same exclusive-source, immutable
 * inventory and disjoint-buffer contract as read512. This grants no write. */
bool ln_n58_wal_data_read4096(struct ln_n58_wal_data *scan,uint32_t epoch,
    uint32_t media_page,uint8_t destination[4096]);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_data_weak_units(const struct ln_n58_wal_data *,uint32_t weak[3]);
bool ln_n58_wal_data_recheck_page(struct ln_n58_wal_data *,uint32_t epoch,unsigned slot);
/* One page of an aligned multi-page request. The first page builds an index
 * of native winners for the run. Each call separately verifies its NAND page. */
bool ln_n58_wal_data_read_run4096(struct ln_n58_wal_data *scan,uint32_t epoch,
    uint32_t first_page,unsigned pages,uint32_t page,uint8_t destination[4096]);
#endif
/* Allocator normalization for a NEW lease only. An empty-membership unit may
 * reset to erase-needed/append0 ONLY after this complete scan read every full
 * physical page FF with no failure. Logical consumed high water otherwise
 * remains preserved. The returned tuple is not immediate allocation/erase
 * authority: all3 copies of a new full BASE/lease+idle must durably fence it
 * before any lower append position can be reused. No committed bit is changed.
 * A bad/unreadable/nonempty unit never receives a reset. Own immutable inputs. */
bool ln_n58_wal_data_allocator_unit(const struct ln_n58_wal_data *scan,unsigned index,
    struct ln_n58_wal_data_unit *unit);
bool ln_n58_wal_data_allocator_state(const struct ln_n58_wal_data *scan,uint8_t *out,unsigned bytes);
/* First copy destination from the complete reservation quota below. Ordinary
 * DATA/evacuation allocation must use the whole exclusion mask, not only this
 * first group. Every reserved group is physically FF on all four CEs.
 * UINT_MAX means no such reserve, including older single-group bounded pools;
 * this does not grant compaction, copying, erasure or full-capacity support. */
unsigned ln_n58_wal_data_merge_reserve(const struct ln_n58_wal_data *scan);
/* Whole-group reserves derived from this complete BASE and immutable pins.
 * Where the DATA pool can sustain it, retain one empty group per still-owned
 * recovery group PLUS a reusable copy group. A pin-preserving copy can then
 * consume one group without losing future copy space. At least one other
 * group remains for ordinary DATA and its physical evacuation reserve.
 * Older bounded pools retain their one-group policy and cannot admit the
 * pin-preserving copy. False means the complete quota is currently absent;
 * normal allocation must wait for fresh recovery/reclamation, never borrow it.
 * Mask bits are DATA unit indices, not physical block/erase permission. */
bool ln_n58_wal_data_merge_reserves(const struct ln_n58_wal_data *,uint32_t excluded[3],unsigned *first_group);
/* Advisory only: a complete reserve quota exists after allocator normalization,
 * but inherited logical high water still excludes it. The owner must first
 * publish that normalization on all3 BASE/leases, finish reclamation and retire
 * this inventory, then recover afresh. This never lowers a live high water or
 * grants allocation, program or erase authority. */
bool ln_n58_wal_data_merge_needs_fold_recovery(const struct ln_n58_wal_data *);
#endif
