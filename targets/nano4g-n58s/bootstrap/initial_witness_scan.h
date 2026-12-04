#ifndef LINNET_N58_INITIAL_WITNESS_SCAN_H
#define LINNET_N58_INITIAL_WITNESS_SCAN_H
#include "initial_witness.h"
#include "recovery_root.h"
enum ln_n58_initial_witness_page {
    LN_N58_WITNESS_PAGE_FF=1,LN_N58_WITNESS_PAGE_PRISTINE=2,
    LN_N58_WITNESS_PAGE_CORRECTED=3,LN_N58_WITNESS_PAGE_DAMAGED=4,
    LN_N58_WITNESS_PAGE_UNREADABLE=5,LN_N58_WITNESS_PAGE_UNSAFE=6
};
enum ln_n58_initial_witness_inventory {
    LN_N58_WITNESS_INVENTORY_PENDING=0,LN_N58_WITNESS_INVENTORY_EMPTY=1,
    LN_N58_WITNESS_INVENTORY_ROOT=2,LN_N58_WITNESS_INVENTORY_INTENT=3,
    LN_N58_WITNESS_INVENTORY_CONTRADICTORY=4,LN_N58_WITNESS_INVENTORY_UNKNOWN=5,
    LN_N58_WITNESS_INVENTORY_UNSAFE=6
};
struct ln_n58_initial_witness_scan {
    struct ln_n58_initial_witness intent;
    struct ln_n58_recovery_root root;
    uint8_t projection[4096],intent_sha256[32];
    uint32_t epoch,prefix_rows,capacity,next,result,error;
    uint32_t intent_mask,root_mask,corrected_mask,unknown_mask;
    bool started,active,complete,mismatch,unsafe_latched;
};
/* CPU-only complete ordered inventory of all three secondary boot tails.
 * Caller first authenticates the canonical primary/Apple prefixes and obtains
 * fresh independent full-physical reads and Boot-BCH outcomes. No host status
 * or magic-only recognition substitutes for that acquisition. ZERO once after
 * reset. All state/buffers stay exclusively owned and disjoint.
 *
 * EMPTY proves only an observed FF tail; an FF-looking attempted program can
 * still exist. It supplies no fresh erase generation. INTENT is a consumed
 * fence, including just one member. ROOT+INTENT is explicitly contradictory.
 * ROOT means only a syntactically valid record, never selection or quorum.
 * Corrected, unknown, misplaced and incomplete evidence stays inspection-only.
 * This reader never grants retry, erase, clone, Root publication or retirement.
 * Typed retirement needs an independently reconstructed complete postcondition.
 * No hardware/USB/startup interface invokes this module. */
bool ln_n58_initial_witness_scan_begin(struct ln_n58_initial_witness_scan *scan,
    uint32_t epoch,unsigned apple_prefix_rows);
/* Fixed order: CE1 tail, then CE2 tail, then CE3 tail. FF/damaged/unreadable
 * inputs have no logical frame. PRISTINE/CORRECTED require a fully decoded
 * disjoint1536-byte frame. Unsafe status consumes this lifetime immediately. */
bool ln_n58_initial_witness_scan_page(struct ln_n58_initial_witness_scan *scan,
    uint32_t epoch,unsigned ce,unsigned page,enum ln_n58_initial_witness_page status,
    const uint8_t frame[1536]);
bool ln_n58_initial_witness_scan_finish(struct ln_n58_initial_witness_scan *scan,uint32_t epoch);
#endif
