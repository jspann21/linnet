#ifndef LINNET_N58_RECOVERY_CONTEXT_SCAN_H
#define LINNET_N58_RECOVERY_CONTEXT_SCAN_H
#include "recovery_context.h"
#include "recovery_scan.h" /* Shared read-status/error vocabulary only. */
#include "recovery_root_scan.h"
struct ln_n58_context_scan {
    struct ln_n58_context_policy policy;
    uint8_t sha256[32];
    uint8_t *table;
    uint32_t epoch,capacity,next,error,union_fragments;
    uint32_t fragments[3],pristine[3],location[3][3];
    uint32_t high_water[3],damaged_mask,unreadable_mask,complete_mask,pristine_mask;
    bool active,complete,unsafe_latched;
};
/* Exact highest OPEN Root context, or independently frozen proposed context,
 * only. No orphan confers authority. INIT/DRAIN is a full4096-byte SHA-bound
 * record, never a partial plan. Visit every tail page in physical-member order;
 * physical roles and idle read ownership are independently admitted. Zero once
 * at hardware reset; epochs strictly increase; uncertain DMA latches quarantine.
 * Union recovery and complete/pristine independent replicas are distinct.
 * Disjoint exclusively retained state, policy, digest,4096 table and scratch.
 * No I/O, startup selection, write authority or native pool admission. */
bool ln_n58_context_scan_begin(struct ln_n58_context_scan *scan,
    const struct ln_n58_context_policy *policy,const uint8_t sha256[32],
    unsigned capacity,uint32_t epoch,uint8_t table[4096],unsigned bytes);
bool ln_n58_context_scan_page(struct ln_n58_context_scan *scan,uint32_t epoch,
    unsigned member,unsigned ordinal,enum ln_n58_recovery_page status,
    const uint8_t frame[1536],uint8_t fragment[1404]);
bool ln_n58_context_scan_finish(struct ln_n58_context_scan *scan,uint32_t epoch);
/* Fresh exact full-record/pristine-replica evidence under the SAME namespace
 * high waters and RAM epoch as head. root may be the selected OPEN Root or an
 * independently prepared next OPEN Root. This still grants no write lease. */
bool ln_n58_context_scan_matches(const struct ln_n58_context_scan *scan,
    const struct ln_n58_recovery_root_scan *head,const struct ln_n58_recovery_root *root,unsigned mask);
#endif
