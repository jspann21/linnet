#ifndef LINNET_N58_INITIAL_QUARANTINE_H
#define LINNET_N58_INITIAL_QUARANTINE_H
#include "recovery_root.h"
#include "recovery_pins.h"

/* Recovery binds this optional record to the image. A matching hardware
 * identity identifies the block to exclude. Verified-remap admission requires
 * a record. An all-zero record encodes an absent exclusion. */
extern const uint8_t ln_n58_initial_quarantine_policy[512];
struct ln_n58_initial_quarantine_target {
    uint32_t ce,virtual_block,physical_block,row;
};
enum ln_n58_initial_quarantine_result {
    LN_N58_INITIAL_QUARANTINE_REJECTED=-1,LN_N58_INITIAL_QUARANTINE_ABSENT=0,
    LN_N58_INITIAL_QUARANTINE_CANDIDATE=1,LN_N58_INITIAL_QUARANTINE_CONTROL=2,
    LN_N58_INITIAL_QUARANTINE_REMAPPED=3
};
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
#define LN_N58_INITIAL_QUARANTINE_REQUIRED LN_N58_INITIAL_QUARANTINE_REMAPPED
#else
#define LN_N58_INITIAL_QUARANTINE_REQUIRED LN_N58_INITIAL_QUARANTINE_CONTROL
#endif
/* Parse and bind the candidate to all four Root chip IDs and factory digests.
 * Return -1 on invalid policy/Root, 0 when absent or its valid hardware rule
 * does not apply, or 1 when the candidate matches. Verified-remap images still
 * reject a missing immutable record; a nonmatching factory is not a defect. */
int ln_n58_initial_quarantine_candidate(const struct ln_n58_recovery_root *root,
    struct ln_n58_initial_quarantine_target *target);
/* The supported DRAIN checkpoint contains twelve referenced pages and a
 * commit. Select the lowest other control that preserves the whole original
 * checkpoint and excludes the suspect. Inputs come from the admitted FTL or
 * retained BASE. Zero means no candidate. Physical eligibility is separate. */
#define LN_N58_INITIAL_QUARANTINE_REFERENCES 12u
unsigned ln_n58_initial_quarantine_alternate(const uint16_t controls[3],unsigned suspect,
    uint32_t commit_page,const uint32_t references[LN_N58_INITIAL_QUARANTINE_REFERENCES]);
/* CPU-only check of the current CLOSED mapper. The caller must first obtain
 * complete original stock evidence from the same retained mapper epoch. */
bool ln_n58_volume_initial_quarantine_control(uint32_t epoch,
    const struct ln_n58_initial_quarantine_target *target,const struct ln_n58_recovery_pins *pins);
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
struct ln_n58_factory_bbt;
/* Under the fully decoded native VFL/factory grammar, prove that the old
 * direct physical address has no virtual preimage. Zero means refusal. */
unsigned ln_n58_initial_quarantine_replacement(const struct ln_n58_initial_quarantine_target *target,
    const uint8_t *context,const struct ln_n58_factory_bbt *factory,unsigned usable);
/* Requires a fresh complete stock admission in this epoch. Independently
 * re-reads the selected group's eight physical pages before pool admission. */
bool ln_n58_volume_initial_quarantine_remap(uint32_t epoch,
    const struct ln_n58_initial_quarantine_target *target,const struct ln_n58_recovery_pins *pins);
#endif
/* Read-only classification of the fixed historical candidate in the current
 * fully audited original mapper. The report binds the proposal and ADM1; it
 * neither changes the control-only policy nor authorizes any destination.
 * Recovery pins do not exist at this preparation stage and are reported as
 * unknown. False leaves output unchanged. No NAND I/O is performed here. */
bool ln_n58_volume_initial_quarantine_observe(uint32_t epoch,
    const struct ln_n58_recovery_root *root,const uint8_t admission[1024],
    const uint8_t proposal_sha256[32],uint8_t out[256]);
/* For a retained, independently decoded BASE and its original INITIAL/ACTIVE
 * Root, reconstruct the immutable image's required exclusion. Return -1 on
 * rejection, 0 when absent, 2 for a direct control or 3 for a verified
 * remap. Only success sets virtual_block. The caller retains all inputs
 * exclusively and supplies a separate output. This grants no write access. */
struct ln_n58_wal_baseline;
int ln_n58_initial_quarantine_control(const struct ln_n58_recovery_root *root,
    const uint8_t init[4096],const struct ln_n58_recovery_pins *pins,
    const struct ln_n58_wal_baseline *base,unsigned *virtual_block);
#endif
