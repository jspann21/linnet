#ifndef LINNET_N58_JOURNAL_PUBLISH_H
#define LINNET_N58_JOURNAL_PUBLISH_H
#include "journal_scan.h"
enum ln_n58_root_action_kind {
    LN_N58_ROOT_ACTION_COPY=1,LN_N58_ROOT_ACTION_EMPTY=2,
    LN_N58_ROOT_ACTION_PROGRAM=3,LN_N58_ROOT_ACTION_VERIFY=4,
    LN_N58_ROOT_ACTION_IDLE=5,LN_N58_ROOT_ACTION_DONE=6,LN_N58_ROOT_ACTION_FAILED=7
};
enum ln_n58_root_observation {
    LN_N58_ROOT_OBS_READ=1,LN_N58_ROOT_OBS_RAW_FF=2,LN_N58_ROOT_OBS_PROGRAM=3,
    LN_N58_ROOT_OBS_IDLE=4,LN_N58_ROOT_OBS_FAILED=5,LN_N58_ROOT_OBS_UNCERTAIN=6
};
enum ln_n58_root_publish_error {
    LN_N58_ROOT_PUB_OK=0,LN_N58_ROOT_PUB_ARGUMENT=1,LN_N58_ROOT_PUB_SOURCE=2,
    LN_N58_ROOT_PUB_TRANSITION=3,LN_N58_ROOT_PUB_SPACE=4,LN_N58_ROOT_PUB_IO=5,
    LN_N58_ROOT_PUB_DATA=6,LN_N58_ROOT_PUB_UNCERTAIN=7
};
struct ln_n58_root_publish_work {
    _Alignas(32) uint8_t canonical[4096],frame[1536],raw[4352];
};
struct ln_n58_root_action {
    uint32_t kind,sequence,member,ordinal,physical_bytes;
    uint8_t claim[32],physical_sha256[32];
};
struct ln_n58_root_event {
    uint32_t sequence,member,ordinal,physical_bytes,status;
    uint8_t claim[32],physical_sha256[32];
};
struct ln_n58_root_publish {
    struct ln_n58_journal_root desired;
    struct ln_n58_root_publish_work *work;
    uint8_t claim[32],digest[32],expected[32],erased[32];
    uint32_t phase,error,sequence,member,ordinal,capacity,required,verified;
    uint32_t source_page[3],append[3];
    bool active,unsafe_latched,already_applied;
};
/* Pure publication coordinator. ZERO-INITIALIZE state once at hardware reset.
 * No NAND I/O, fresh admission, image/data flush, Apple-prefix restoration,
 * DMA allocation, raw program/erase permission or semantic ACK is supplied.
 * The native owner must first freeze mutations and independently admit exact
 * artifacts, geometry, all regions/prefixes, current source and quiescent DMA.
 * claim binds observations from that OWNED admission; never accept USB-provided
 * digests/statuses as hardware evidence. Work buffers are CPU data, not a DMA
 * lease. They remain exclusively owned through the final idle observation.
 * UNCERTAIN permanently quarantines this state/work until hardware reset. */
bool ln_n58_root_publish_begin(struct ln_n58_root_publish *p,const struct ln_n58_root_scan *source,
    const uint8_t desired[4096],const uint8_t claim[32],unsigned torn_per_record,
    struct ln_n58_root_publish_work *work);
/* Returns ordinal relative to the admitted root tail, never a raw NAND address.
 * PROGRAM bytes are work.raw[0..physical_bytes); the backend must stage them in
 * its own admitted uncached DMA allocation. Repeated queries retain the same
 * sequence; the backend must execute each sequence at most once. */
bool ln_n58_root_publish_action(const struct ln_n58_root_publish *p,struct ln_n58_root_action *out);
/* An event must match the current claim, sequence and exact location. Complete
 * raw physical SHA is required for FF and readback. The backend must establish
 * program completion/known-idle independently. Failure never produces DONE.
 * DONE for an INTENT means only the two non-victim copies are verified; the
 * separate reclamation owner must still restore/checkpoint the victim and close
 * all three before ordinary admission or acknowledgement. Corrected copies
 * remain current identities but same-head repair appends fresh encoded copies;
 * a new transition requires all three current copies pristine. INTENT repair
 * verifies only its two non-victims; a degraded victim checkpoint still requires
 * the independently admitted reclamation owner to restore/checkpoint it again. */
bool ln_n58_root_publish_observe(struct ln_n58_root_publish *p,const struct ln_n58_root_event *event);
#endif
