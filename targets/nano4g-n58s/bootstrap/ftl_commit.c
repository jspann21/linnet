/* Original Linnet interruption evidence rules. In particular, a damaged last
 * witness is not proof of an interrupted, unacknowledged write. A valid commit
 * with lost data never selects the older mapping as a successful recovery. */
#include "ftl_commit.h"
static bool valid(unsigned value){
    return value>=LN_N58_FTL_PAGE_ERASED&&value<=LN_N58_FTL_PAGE_CONFLICT;
}
void ln_n58_ftl_commit_classify(const struct ln_n58_ftl_commit_evidence *e,
                               struct ln_n58_ftl_commit_decision *d){
    if(!d)return;
    *d=(struct ln_n58_ftl_commit_decision){.error=1};
    if(!e||!e->source_admitted||!e->old_mapping_bound||!e->independent_copies)return;
    unsigned intents=0,commits=0,empty_intents=0,empty_commits=0;
    for(unsigned n=0;n<2;n++){
        if(!valid(e->intent[n])||!valid(e->commit[n])||
           e->intent[n]==LN_N58_FTL_PAGE_CONFLICT||e->commit[n]==LN_N58_FTL_PAGE_CONFLICT){
            d->error=2;return;
        }
        if(e->intent[n]==LN_N58_FTL_PAGE_MATCH)intents|=1u<<n;
        if(e->commit[n]==LN_N58_FTL_PAGE_MATCH)commits|=1u<<n;
        if(e->intent[n]==LN_N58_FTL_PAGE_ERASED)empty_intents|=1u<<n;
        if(e->commit[n]==LN_N58_FTL_PAGE_ERASED)empty_commits|=1u<<n;
    }
    if(!valid(e->data)||e->data==LN_N58_FTL_PAGE_CONFLICT){d->error=3;return;}
    d->error=0;
    if(!intents){
        if(empty_intents==3&&empty_commits==3&&e->data==LN_N58_FTL_PAGE_ERASED){
            d->outcome=LN_N58_FTL_COMMIT_ABSENT;d->old_mapping_may_remain=true;
        }else{d->outcome=LN_N58_FTL_COMMIT_AMBIGUOUS;d->error=4;}
        return;
    }
    if(commits){
        if(e->data!=LN_N58_FTL_PAGE_MATCH){
            d->outcome=LN_N58_FTL_COMMIT_LOST_DATA;d->error=5;return;
        }
        d->current_data_verified=true;
        /* A valid independently bound commit is enough to retain the new
         * readable data. Fresh acknowledgement and further mutation wait for
         * both exact intent/commit copies and their readback. */
        d->host_ack_allowed=intents==3&&commits==3;
        d->outcome=d->host_ack_allowed?LN_N58_FTL_COMMIT_VERIFIED:LN_N58_FTL_COMMIT_DEGRADED;
        return;
    }
    if(empty_commits!=3){
        /* Invalid/uncorrectable witnesses could have been acknowledged before
         * later damage. Even a matching target cannot establish that history. */
        d->outcome=LN_N58_FTL_COMMIT_AMBIGUOUS;d->error=6;return;
    }
    if(intents!=3){
        if(e->data==LN_N58_FTL_PAGE_ERASED){
            d->outcome=LN_N58_FTL_COMMIT_INTENT_ONLY;d->old_mapping_may_remain=true;
        }else{d->outcome=LN_N58_FTL_COMMIT_AMBIGUOUS;d->error=7;}
        return;
    }
    if(e->data==LN_N58_FTL_PAGE_MATCH){
        /* Data is complete but no acknowledgement was durable. The owner may
         * finish publication after new destination admission; this decision
         * itself neither emits a commit nor changes the live mapping. */
        d->outcome=LN_N58_FTL_COMMIT_DATA_READY;d->current_data_verified=true;
    }else{
        d->outcome=LN_N58_FTL_COMMIT_INTENT_ONLY;d->old_mapping_may_remain=true;
    }
}
