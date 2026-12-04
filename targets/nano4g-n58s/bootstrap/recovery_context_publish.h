#ifndef LINNET_N58_RECOVERY_CONTEXT_PUBLISH_H
#define LINNET_N58_RECOVERY_CONTEXT_PUBLISH_H
#include "recovery_context_scan.h"
#include "journal_publish.h"
struct ln_n58_context_publish_work {
    _Alignas(32) uint8_t canonical[4096],projection[4096],frame[1536],raw[4352];
};
struct ln_n58_context_publish {
    struct ln_n58_context_policy policy;
    uint8_t sha256[32];
    const uint8_t *table;
    struct ln_n58_context_publish_work *work;
    uint8_t claim[32],head_sha256[32],expected[32],erased[32];
    uint32_t epoch,phase,error,sequence,member,index,ordinal,capacity,physical_bytes;
    uint32_t append[3],verified[3],source_page[3][3];
    bool active,unsafe_latched;
};
/* Pure all3 context replication, NO raw I/O/admission/write permission.
 * Complete pristine all3 STABLE Root and R-map precede preparation. CLOSED
 * prepares INIT with the exact original legacy context/controls/VFL identities.
 * OPEN may repair its exact context or prepare DRAIN after current INIT has
 * complete pristine all3 copies. Current/proposed inventories use the SAME
 * fresh epoch and whole namespace high waters. Partial proposed fragments are
 * checked against the independently validated full4096-byte proposal. Orphans
 * consume space. Missing/corrected fragments append with FF/program/raw-readback;
 * pristine copies receive fresh full physical readback. Reserve all missing
 * attempts, next Root and a whole K_R+3 reclamation rotation. No erase emitted.
 * ZERO once at reset, fresh native-owned claim, exclusive disjoint buffers.
 * Uncertain DMA quarantines until reset. DONE is only all3 copies+idle, never
 * OPEN/DRAIN Root publication, permission to initialize/retire, or semantic ACK.
 * Native owner still must prove the complete pool/retirement plan and freeze
 * all owners; a well-formed plan alone establishes none of those prerequisites. */
bool ln_n58_context_publish_begin(struct ln_n58_context_publish *publisher,
    const struct ln_n58_recovery_root_scan *head,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *current,const struct ln_n58_context_scan *prepared,
    const uint8_t proposal[4096],const uint8_t claim[32],unsigned torn_per_record,
    struct ln_n58_context_publish_work *work);
/* The native OPEN owner supplies an independently audited live mapper record. */
bool ln_n58_context_publish_open_begin(struct ln_n58_context_publish *publisher,
    const struct ln_n58_recovery_root_scan *head,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *prepared,const uint8_t *proposal,const uint8_t *claim,
    unsigned torn_per_record,struct ln_n58_context_publish_work *work,const uint8_t *evidence);
bool ln_n58_context_publish_action(const struct ln_n58_context_publish *publisher,struct ln_n58_root_action *action);
bool ln_n58_context_publish_observe(struct ln_n58_context_publish *publisher,const struct ln_n58_root_event *event);
#endif
