#ifndef LINNET_N58_FTL_RECOVERY_H
#define LINNET_N58_FTL_RECOVERY_H
#include "ftl_control.h"
/* Reconcile an admitted historical allocation table with the independent
 * endpoint/log replay. This is read-only evidence, never erase authority.
 * Owners and maps live in caller-owned resident memory, not mapper scratch. */
struct ln_n58_ftl_recovery {
    uint32_t phase,error,usable,pages,logical,next_base,scanned_logs,live_logs;
    uint32_t moved_bases,missing_bases,stale_logs,free_count,changed_free,maximum;
    uint32_t historical_maximum,historical_phase,expected_logs;
    const struct ln_n58_ftl_control *control;
    const uint16_t *historical;
    uint16_t map[8192],free[20],log_blocks[18];
    uint8_t owner[8192];
};
void ln_n58_ftl_recovery_begin(struct ln_n58_ftl_recovery *state,
    const struct ln_n58_ftl_control *control,const uint16_t historical[8192],unsigned logs);
/* Bases arrive in logical order. FFFF means no closed base was observed:
 * retain the historical reservation, without inventing readable blank data. */
void ln_n58_ftl_recovery_base(struct ln_n58_ftl_recovery *state,unsigned logical,
                              unsigned closed,uint32_t sequence);
/* Count only pages that won the independent complete replay, not every page
 * in an interrupted/stale log. sequence is the maximum of those winning pages. */
void ln_n58_ftl_recovery_log(struct ln_n58_ftl_recovery *state,unsigned index,
    unsigned logical,unsigned block,unsigned current_pages,uint32_t sequence);
void ln_n58_ftl_recovery_finish(struct ln_n58_ftl_recovery *state);
void ln_n58_ftl_recovery_status(const struct ln_n58_ftl_recovery *state,uint32_t out[16]);
#endif
