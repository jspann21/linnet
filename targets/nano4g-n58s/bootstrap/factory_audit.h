#ifndef LINNET_N58_FACTORY_AUDIT_H
#define LINNET_N58_FACTORY_AUDIT_H
#include "factory_bbt.h"
/* Complete read-only search of the dynamically discovered special-record
 * region and listed reserved blocks outside it. Known factory-bad blocks are
 * excluded unless the record explicitly reserves them for special records.
 * Every other page is observed; erased prefixes do not truncate coverage. */
struct ln_n58_factory_audit {
    uint32_t phase,error,epoch,source_seal,baseline_row,floor,ordinal;
    uint32_t block,page,reads,skipped,records,baseline_seen;
    uint8_t digest[32];
    const struct ln_n58_factory_bbt *source;
    uint32_t historical_excluded;
};
bool ln_n58_factory_audit_begin(struct ln_n58_factory_audit *state,
    const struct ln_n58_factory_bbt *record,const uint8_t data[4096],
    const uint8_t metadata[10],unsigned row,uint32_t epoch);
bool ln_n58_factory_audit_target(const struct ln_n58_factory_audit *state,uint32_t *row);
/* status -1 failure, 0 whole physical page erased, 1 complete ECC-admitted
 * possible record, 2 ECC-admitted first codeword identifies a different
 * record/data page. Status2 must never be inferred from uncorrected bytes. */
void ln_n58_factory_audit_page(struct ln_n58_factory_audit *state,uint32_t row,
    int status,const uint8_t data[4096],const uint8_t metadata[10]);
bool ln_n58_factory_audit_valid(const struct ln_n58_factory_audit *state,uint32_t epoch);
/* INITIAL replay only: the native owner has independently authenticated CTX2,
 * original blank-pool admission, unchanged fresh VFL and this physical tuple.
 * Advance an exact target page without pretending to read/classify its private
 * bytes. A reserved/record block can never be skipped. Such an audit is NEVER
 * fresh factory admission; original_valid additionally requires the owner's
 * full original-evidence equality checks. No write/blank-page grant. */
bool ln_n58_factory_audit_initial_skip(struct ln_n58_factory_audit *state,uint32_t row);
bool ln_n58_factory_audit_original_valid(const struct ln_n58_factory_audit *state,uint32_t epoch);
bool ln_n58_factory_audit_matches(const struct ln_n58_factory_audit *state,const uint8_t data[4096]);
void ln_n58_factory_audit_status(const struct ln_n58_factory_audit *state,uint32_t out[14]);
#endif
