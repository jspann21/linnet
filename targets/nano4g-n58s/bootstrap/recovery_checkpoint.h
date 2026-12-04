#ifndef LINNET_N58_RECOVERY_CHECKPOINT_H
#define LINNET_N58_RECOVERY_CHECKPOINT_H
#include "recovery_root_scan.h"
#include "recovery_context.h"
enum ln_n58_checkpoint_page {
    LN_N58_CHECKPOINT_RAW_FF=1,LN_N58_CHECKPOINT_TORN=2,
    LN_N58_CHECKPOINT_PRISTINE=3,LN_N58_CHECKPOINT_CORRECTED=4,
    LN_N58_CHECKPOINT_UNREADABLE=5,LN_N58_CHECKPOINT_UNCERTAIN=6
};
struct ln_n58_recovery_checkpoint {
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    const uint8_t *table;
    const uint8_t *context;
    struct ln_n58_context_policy context_policy;
    uint8_t context_sha256[32];
    uint8_t head_sha256[32];
    uint32_t epoch,victim,capacity,next,error,attempt_limit,fragments,pristine;
    uint32_t high_water,checkpoint_page,record_attempts,remaining_close_attempts;
    bool active,complete,unsafe_latched;
};
/* Pure audit of a victim AFTER independently verified full Apple-prefix
 * restoration. Uses selected highest INTENT and its exact validated map,
 * never the stale victim as a selector. Root/map inventory and fresh independent
 * source admission must precede this call. CLOSED INTENT has K=0 and requires
 * table=NULL/table_bytes=0/context=NULL; it never authorizes an orphan map or
 * context. OPEN requires its full exact context as well as the R map.
 * This supplies no erase/read/write
 * permission, prefix authentication or non-victim restoration guarantee.
 * ZERO once after hardware reset; epoch must strictly increase for reuse.
 * Caller exclusively owns exact table bytes until finish. */
bool ln_n58_recovery_checkpoint_begin(struct ln_n58_recovery_checkpoint *audit,
    const struct ln_n58_recovery_root_scan *head,uint32_t epoch,
    const uint8_t *table,unsigned table_bytes,const uint8_t context[4096],unsigned torn_per_record);
/* Feed all victim-tail pages in ordinal order. RAW_FF means full physical FF;
 * TORN means known-idle nonFF without a valid decoded frame, not a read failure.
 * All valid records must be exact current map/context fragments or exact intent
 * Root4. A usable checkpoint follows PRISTINE coverage of all K_R+3 fragments.
 * Corrected bytes retain identity but never count as a pristine rebuilt copy.
 * Scratch:4096 projection +1404 fragment, all disjoint from state/table/frame.
 * Unknown read ownership latches unsafe. Known-idle unreadable aborts the proof. */
bool ln_n58_recovery_checkpoint_page(struct ln_n58_recovery_checkpoint *audit,
    uint32_t epoch,unsigned ordinal,enum ln_n58_checkpoint_page status,
    const uint8_t frame[1536],uint8_t scratch[4096],uint8_t fragment[1404]);
/* Requires an exact pristine intent checkpoint, every current fragment pristine,
 * bounded ACTUAL consumed prefix and complete raw-FF suffix. At most the
 * admitted torn CLOSE attempts can follow its last pristine checkpoint; they
 * consume remaining_close_attempts rather than receiving a fresh retry budget.
 * high_water, not
 * K+1 or an assumed ordinal0, gives the remaining append space. Gaps below it,
 * torn pages and duplicate copies are all consumed. This is not a close ACK;
 * Root4 publication still needs non-victim evidence and final idle proof. */
bool ln_n58_recovery_checkpoint_finish(struct ln_n58_recovery_checkpoint *audit,uint32_t epoch);
#endif
