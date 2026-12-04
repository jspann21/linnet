#ifndef LINNET_N58_FTL_COMMIT_H
#define LINNET_N58_FTL_COMMIT_H
#include <stdbool.h>
#include <stdint.h>
/* Evidence supplied only after complete raw reads, BCH/record validation and
 * exact transaction/hash binding. An erased witness is a complete physical
 * all-FF page, never an invalid header or an uncorrectable page. This pure
 * decision grants no allocation, program or erase authority. */
enum ln_n58_ftl_page_evidence {
    LN_N58_FTL_PAGE_ERASED=1,
    LN_N58_FTL_PAGE_MATCH,
    LN_N58_FTL_PAGE_DAMAGED,
    LN_N58_FTL_PAGE_CONFLICT
};
enum ln_n58_ftl_commit_outcome {
    LN_N58_FTL_COMMIT_REFUSED=0,
    LN_N58_FTL_COMMIT_ABSENT,
    LN_N58_FTL_COMMIT_INTENT_ONLY,
    LN_N58_FTL_COMMIT_DATA_READY,
    LN_N58_FTL_COMMIT_VERIFIED,
    LN_N58_FTL_COMMIT_DEGRADED,
    LN_N58_FTL_COMMIT_LOST_DATA,
    LN_N58_FTL_COMMIT_AMBIGUOUS
};
struct ln_n58_ftl_commit_evidence {
    enum ln_n58_ftl_page_evidence intent[2],commit[2],data;
    /* Fresh admission of the generation/control placement and an independent
     * binding to the older mapping. These cannot be inferred from this record. */
    bool source_admitted,old_mapping_bound,independent_copies;
};
struct ln_n58_ftl_commit_decision {
    enum ln_n58_ftl_commit_outcome outcome;
    uint32_t error;
    bool current_data_verified,host_ack_allowed,old_mapping_may_remain;
};
void ln_n58_ftl_commit_classify(const struct ln_n58_ftl_commit_evidence *evidence,
                               struct ln_n58_ftl_commit_decision *decision);
#endif
