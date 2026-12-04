#ifndef LINNET_N58_INITIAL_WITNESS_H
#define LINNET_N58_INITIAL_WITNESS_H
#include <stdbool.h>
#include <stdint.h>
#define LN_N58_INITIAL_WITNESS_BYTES 1536u
#define LN_N58_INITIAL_WITNESS_BODY 512u
enum ln_n58_initial_witness_mode {
    LN_N58_INITIAL_WITNESS_APPEND=1,LN_N58_INITIAL_WITNESS_RECLAIM=2
};
enum ln_n58_initial_witness_binding {
    LN_N58_WITNESS_POLICY,LN_N58_WITNESS_INSTALLATION,LN_N58_WITNESS_PROPOSAL,
    LN_N58_WITNESS_ADMISSION,LN_N58_WITNESS_RECOVERY_PLACEMENT,
    LN_N58_WITNESS_OLD_VFL,LN_N58_WITNESS_NEXT_VFL,LN_N58_WITNESS_SOURCE_PAGES,
    LN_N58_WITNESS_OWNERSHIP,LN_N58_WITNESS_SPARE_PREIMAGE,LN_N58_WITNESS_FILES,
    LN_N58_WITNESS_BOOT_PREIMAGE,LN_N58_WITNESS_LOGICAL_SOURCE,LN_N58_WITNESS_INITIALIZER,
    LN_N58_WITNESS_BINDINGS
};
/* CPU-only intent syntax, NOT a selected Root or write grant. Native ownership
 * must independently derive every coordinate/hash and seal an exclusive plan.
 * The bounded first case is an unmapped original closed BASE on four CEs.
 * source_pages hashes the ordered128 complete physical frames; logical_source
 * hashes the512 winning logical pages; ownership covers every ring, seed,
 * physical alias, factory exclusion and R whole-block pin. The initializer
 * binding covers exact native code/package semantics, not a host attestation.
 * Aggregate bindings use domain-separated canonical encodings with explicit
 * lengths and coordinates. The spare and slot imply only a syntactic pool
 * bound here; actual usable/pool/cursor/unused ownership needs native proof.
 * Header member0 belongs only to secondary CE1; member1 only to CE2. CE3 stays
 * clean as an authentic Apple prefix rebuild source. Neither member is Root1.
 *
 * A future hardware owner needs fresh complete prefix erase generations before
 * either intent program, verified CE1 then CE2 before any spare mutation, and
 * fresh whole erases of the unused spare AND inactive ring for RECLAIM. A clean
 * read alone cannot establish any of those program leases. Cold observers only
 * classify/retire; no decoded intent authorizes retry, cloning or publication.
 * APPEND syntax is retained for explicit analysis, not a portable fresh-plan
 * writer. A general Root scanner can skip an unknown intent and still select
 * another valid Root; it is not a global intent veto. The fresh owner must
 * reject every Root+intent coexistence and retire all intents before Root1.
 * There is no hardware/USB/startup writer binding in this module. */
struct ln_n58_initial_witness {
    uint32_t mode,blocks,physical_bytes,pages_per_block,parity_bytes,ce;
    uint32_t virtual_block,old_physical,logical_block,closing_sequence,spare_physical;
    uint32_t old_context_row,next_context_row,spare_slot,retained_seed_row,apple_prefix_rows;
    uint8_t binding[LN_N58_WITNESS_BINDINGS][32];
};
/* Syntax only. No IO, NAND ownership, admission or recovery permission. */
bool ln_n58_initial_witness_valid(const struct ln_n58_initial_witness *witness);
/* Buffers remain disjoint and exclusively retained. Reject leaves output
 * unchanged. All padding, complete-body SHA and full frame CRC are canonical.
 * Encoding is not publication; actual media requires the separate Boot-BCH
 * codec and independent full raw readbacks under the future native owner. */
bool ln_n58_initial_witness_encode(const struct ln_n58_initial_witness *witness,
    unsigned member,uint8_t frame[LN_N58_INITIAL_WITNESS_BYTES]);
bool ln_n58_initial_witness_decode(const uint8_t frame[LN_N58_INITIAL_WITNESS_BYTES],
    unsigned member,struct ln_n58_initial_witness *witness);
#endif
