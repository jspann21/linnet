#ifndef LINNET_N58_JOURNAL_PLAN_H
#define LINNET_N58_JOURNAL_PLAN_H
#include <stdbool.h>
#include <stdint.h>
struct ln_n58_journal_plan {
    uint32_t victim[3],remaining[3],record_attempts,publication_epochs;
};
/* Pure capacity preflight for three equal Apple-prefix root tails. Free means
 * the proved, never-programmed suffix after a COMPLETE physical scan; holes,
 * failed reads, torn programs and pages below the high-water mark are consumed.
 * Each logical record reserves1+torn_per_record attempts. Each GC reserves an
 * intent AND close in each non-victim, checkpoint AND close in the erased victim.
 * The complete three-victim rotation must fit before an optional semantic ACK.
 * This bounds interrupted PROGRAM retries per record, not arbitrary repeated
 * failures, erase endurance, raw write authority or image restoration safety. */
bool ln_n58_journal_plan(unsigned capacity,const uint32_t free_pages[3],uint64_t epoch,
    unsigned torn_per_record,bool publication,struct ln_n58_journal_plan *out);
/* Map-aware resource preflight for the future recovery-capsule protocol.
 * carried_fragments is K in the resulting state:0 for CLOSED, otherwise the
 * independently validated current table's complete fragment count. Every victim
 * rebuild then reserves K fragments + root checkpoint + close, each with the
 * same finite retry allowance. The two non-victims still reserve intent+close.
 * prepend_fragments is0 for an existing table, or EXACTLY K when a newly
 * prepared map must be appended in all3 domains before an optional OPEN root.
 * Nonzero prepend requires publication=true. Counts include every fragment;
 * a multi-page map is never one atomic record. Source suffixes must account for
 * orphan/damaged/old map pages too. A change of table/OPEN state requires the
 * new schema, all-owner pins, table/readback/first-root barriers and audited
 * variable checkpoint-prefix proof; this function implements NONE of those.
 * Legacy plan() is exactly this calculation with both fragment counts zero.
 * Additional latent-error append repairs require separately admitted space;
 * this tear budget is not a bound on arbitrary repeated damage or cuts. */
bool ln_n58_journal_plan_map(unsigned capacity,const uint32_t free_pages[3],uint64_t epoch,
    unsigned torn_per_record,unsigned carried_fragments,unsigned prepend_fragments,
    bool publication,struct ln_n58_journal_plan *out);
#endif
