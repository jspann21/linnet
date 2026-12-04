#ifndef LINNET_N58_RECOVERY_CONTEXT_H
#define LINNET_N58_RECOVERY_CONTEXT_H
#include "recovery_root.h"
#define LN_N58_CONTEXT_BYTES 4096u
#define LN_N58_CONTEXT_FRAGMENTS 3u
#define LN_N58_CONTEXT_UNITS 444u
#define LN_N58_CONTEXT_ADMISSION_OFFSET 2048u
#define LN_N58_CONTEXT_ADMISSION_BYTES 1024u
#define LN_N58_CONTEXT_INIT_UNITS 80u
#define LN_N58_CONTEXT_INIT 1u
#define LN_N58_CONTEXT_DRAIN 2u
#define LN_N58_CONTEXT_METADATA 1u
#define LN_N58_CONTEXT_DATA 2u
#define LN_N58_CONTEXT_RETIRED 3u
struct ln_n58_context_policy {
    struct ln_n58_recovery_policy recovery;
    uint32_t usable,media_first_page,media_pages;
};
struct ln_n58_context_unit {
    _Alignas(4) uint16_t block;
    uint16_t virtual_block;
    uint8_t ce,role,reserved[2];
};
struct ln_n58_context_plan {
    uint32_t kind,control_usn,data_sequence,units;
    uint16_t controls[3],reserved;
    uint8_t legacy_sha256[32],vfl_sha256[4][32],factory_sha256[4][32],admission_sha256[32];
    const struct ln_n58_context_unit *unit;
    /* Optional original ADM1 record. INIT-only schema2 preserves provenance
     * across reset; it does not replace fresh physical write admission. */
    const uint8_t *admission_record;
};
/* Private INIT/DRAIN candidate, no I/O or ownership/erase authority. Physical
 * inventory comes ONLY from independently admitted frozen discovery. Every
 * live virtual pool block lists all CEs once with one role. RETIRED entries
 * are DRAIN-only and use virtual_block=UINT16_MAX; actual bad-block/retirement
 * decisions remain the native owner's responsibility. Units are sorted by
 * (ce,physical block), exclude boot block0 and never overlap. INIT needs at
 * least seven metadata virtual blocks and one data virtual block. Larger
 * plans are explicitly unsupported, never truncated. No geometry/unit ID is
 * inferred from the attached device. Canonical padding is FF, CRC4092.
 * A complete full-record SHA, not fragment CRC, is the Root context identity.
 * Caller exclusively retains disjoint buffers; reject never changes outputs. */
bool ln_n58_context_policy_valid(const struct ln_n58_context_policy *policy);
/* Repeated semantic publication needs one further Root attempt budget in
 * every member AFTER a whole rotation. This is stricter than fitting one GC.
 * K_R excludes the three context fragments. Not physical space admission. */
bool ln_n58_context_capacity(unsigned capacity,unsigned torn_per_record,unsigned map_fragments);
bool ln_n58_context_policy_from_root(const struct ln_n58_recovery_root *root,
    struct ln_n58_context_policy *policy);
bool ln_n58_context_encode(const struct ln_n58_context_policy *policy,
    const struct ln_n58_context_plan *plan,uint8_t out[4096]);
bool ln_n58_context_validate(const struct ln_n58_context_policy *policy,
    const uint8_t data[4096],const uint8_t expected_sha256[32]);
/* True only for a complete authenticated schema2 INIT with its original
 * evidence embedded at ADMISSION_OFFSET. Schema1 remains readable but cannot
 * authorize initial no-quorum replay. No I/O or fresh admission is implied. */
bool ln_n58_context_original_admission(const struct ln_n58_context_policy *policy,
    const uint8_t data[4096],const uint8_t expected_sha256[32]);
/* Construct the slot-preserving CLOSED successor of the selected stable Root.
 * The physical publisher must first prove the legacy checkpoint and exact
 * recovery image through the stock mapper and verify all three Root copies. */
bool ln_n58_context_prepare_close(const struct ln_n58_recovery_root *open,const uint8_t *head_sha256,
    const uint8_t *context,struct ln_n58_recovery_root *closed);
bool ln_n58_context_frame_encode(const struct ln_n58_context_policy *policy,
    const uint8_t data[4096],unsigned member,unsigned index,uint8_t out[1536]);
bool ln_n58_context_frame_decode(const struct ln_n58_context_policy *policy,
    const uint8_t expected_sha256[32],const uint8_t frame[1536],unsigned member,
    unsigned index,uint8_t out[1404],unsigned *copied);
#endif
