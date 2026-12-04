#ifndef LINNET_N58_RECOVERY_SCAN_H
#define LINNET_N58_RECOVERY_SCAN_H
#include "recovery_map.h"
#define LN_N58_RECOVERY_MAP_FRAGMENTS ((LN_N58_RECOVERY_MAP_MAX+1403u)/1404u)
enum ln_n58_recovery_page {
    LN_N58_RECOVERY_RAW_FF=1,LN_N58_RECOVERY_OTHER=2,
    LN_N58_RECOVERY_PRISTINE=3,LN_N58_RECOVERY_CORRECTED=4,
    LN_N58_RECOVERY_UNREADABLE=5,LN_N58_RECOVERY_UNCERTAIN=6
};
enum ln_n58_recovery_scan_error {
    LN_N58_RECOVERY_SCAN_OK=0,LN_N58_RECOVERY_SCAN_ARGUMENT=1,
    LN_N58_RECOVERY_SCAN_ORDER=2,LN_N58_RECOVERY_SCAN_UNCERTAIN=3,
    LN_N58_RECOVERY_SCAN_BINDING=4,LN_N58_RECOVERY_SCAN_CONFLICT=5,
    LN_N58_RECOVERY_SCAN_MISSING=6,LN_N58_RECOVERY_SCAN_TABLE=7
};
struct ln_n58_recovery_scan {
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    uint8_t *table;
    uint32_t epoch,capacity,next,error,union_fragments;
    uint32_t fragments[3],pristine[3],location[3][LN_N58_RECOVERY_MAP_FRAGMENTS];
    uint32_t high_water[3],damaged_mask,unreadable_mask,complete_mask,pristine_mask;
    bool active,complete,unsafe_latched;
};
/* Read-only exact-map inventory AFTER an independently admitted full Root scan
 * has selected its highest identity. A caller/USB-supplied reference is not
 * authority. Bootstrap lookup uses only the selected OPEN Root4's exact table;
 * Root3, EMPTY and CLOSED do not authorize recovery startup through an old map.
 * An independently frozen CLOSED preparation may inventory its exact proposed
 * table for replication/resume; its missing result supplies only partial bytes
 * and locations, which must be compared with the separately validated proposal.
 * This exception never changes the authoritative CLOSED bootstrap route.
 * No I/O, pins, execution,
 * physical membership proof or ordinary/write admission is supplied here.
 * ZERO-INITIALIZE once at hardware reset. Epochs increase in this RAM lifetime.
 * The native owner exclusively retains table[reference.bytes] and the state. */
bool ln_n58_recovery_scan_begin(struct ln_n58_recovery_scan *scan,
    const struct ln_n58_recovery_policy *policy,const struct ln_n58_recovery_reference *reference,
    unsigned capacity,uint32_t epoch,uint8_t *table,unsigned bytes);
/* Visit ALL tail pages, member0 then1 then2, ordinal0..capacity-1. Role/member
 * is independently tied to a physical source by admission, never inferred from
 * a fragment header. PRISTINE/CORRECTED are successful complete Boot-BCH reads;
 * correction changes only owned RAM. FF requires original full-physical FF.
 * OTHER covers non-map/damaged non-FF pages with proved idle DMA. UNREADABLE
 * also requires known idle. UNCERTAIN permanently quarantines until reset.
 * Decoded frames and1404-byte fragment scratch must be disjoint from the table
 * and state. Valid unreferenced/orphan maps consume pages but confer no authority.
 * Byte-identical duplicates are allowed. Conflicting current fragments fail. */
bool ln_n58_recovery_scan_page(struct ln_n58_recovery_scan *scan,uint32_t epoch,
    unsigned member,unsigned ordinal,enum ln_n58_recovery_page status,
    const uint8_t frame[1536],uint8_t fragment[LN_N58_RECOVERY_FRAGMENT_DATA]);
/* Success means one exact complete hash-validated table is recoverable, possibly
 * assembled from surviving matching fragments. It is NOT a claim of independent
 * full replicas. complete_mask/pristine_mask report those separately; ordinary
 * publication/GC must independently require/repair the appropriate full copies.
 * Known-idle unreadable pages remain reported even if other matching fragments
 * supply R. This result cannot make an unreadable Root namespace authoritative.
 * Corrected copies preserve current identity and can bootstrap recovery-only R.
 * No partial table may be interpreted or used to read source addresses. */
bool ln_n58_recovery_scan_finish(struct ln_n58_recovery_scan *scan,uint32_t epoch);
struct ln_n58_recovery_root_scan;
struct ln_n58_recovery_root;
/* Exact fresh full-table/pristine-replica evidence under the same namespace
 * epoch/high waters as head. root is selected or independently proposed OPEN.
 * Independent descriptor/physical membership and ownership are still required. */
bool ln_n58_recovery_scan_matches(const struct ln_n58_recovery_scan *scan,
    const struct ln_n58_recovery_root_scan *head,const struct ln_n58_recovery_root *root,unsigned mask);
#endif
