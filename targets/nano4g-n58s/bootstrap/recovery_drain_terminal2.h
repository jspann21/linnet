#ifndef LINNET_N58_RECOVERY_DRAIN_TERMINAL2_H
#define LINNET_N58_RECOVERY_DRAIN_TERMINAL2_H
#include "recovery_drain_legacy.h"
#include "vfl_retirement_sequence.h"
struct ln_n58_drain_terminal2_work {
 struct ln_n58_drain_reference source_reference;
 struct ln_n58_drain_plan_work source;
 struct ln_n58_drain_legacy_work legacy;
 struct ln_n58_drain_legacy_layout layout;
 struct ln_n58_vfl_sequence_source sequence_source[4];
 struct ln_n58_vfl_retirement_target target[LN_N58_VFL_RETIREMENT_MAX];
 struct ln_n58_vfl_retirement_sequence sequence;
 uint8_t context_sha256[32],vfl_sha256[4][32],manifest[512];
 struct ln_n58_context_unit terminal_units[80+LN_N58_VFL_RETIREMENT_MAX];
 uint32_t error;
};
/* CPU-only DTP2/DTR2 format. The full unchanged DRP1 source authenticates the
 * COMPLETE retired set; fixed targets are derived from that source, never
 * supplied by the host. Up to8 explicit retirement steps; unsupported counts
 * refuse. Every planned predecessor still requires actual verified publication
 * and fresh rediscovery before the next step. No stage/fence/NAND/D0/Apple/
 * CLOSED/primary or migration admission is supplied. All buffers exclusive,
 * retained and disjoint; false invalidates every output and work value.
 * V1 envelopes are refused explicitly. */
bool ln_n58_drain_terminal2_prepare(const struct ln_n58_drain_plan_view *,
 const struct ln_n58_drain_legacy_layout *,struct ln_n58_drain_terminal2_work *,
 uint8_t manifest[512],uint8_t records[LN_N58_DRAIN_LEGACY_BYTES]);
bool ln_n58_drain_terminal2_decode(const struct ln_n58_drain_reference *,
 const uint8_t *,uint8_t *,unsigned,struct ln_n58_drain_terminal2_work *,
 struct ln_n58_drain_plan_view *,uint8_t records[LN_N58_DRAIN_LEGACY_BYTES]);
bool ln_n58_drain_terminal2_context(const struct ln_n58_drain_reference *,
 const uint8_t *,uint8_t *,unsigned,struct ln_n58_drain_terminal2_work *,
 struct ln_n58_drain_plan_view *,uint8_t records[LN_N58_DRAIN_LEGACY_BYTES],uint8_t context[4096]);
/* Assemble a terminal plan from an already frozen native source bundle.
 * Bundle order is ROOT, INIT, map, selected lease, then its BASE snapshot.
 * All memory spans are exclusive and disjoint. The owner still must prove
 * the live media, reserve boot-tail space and publish the verified result. */
bool ln_n58_drain_terminal2_pack(const uint8_t *bundle,unsigned base_bytes,unsigned map_bytes,
    const struct ln_n58_drain_legacy_layout *,uint8_t *wire,struct ln_n58_drain_reference *,
    uint32_t table[LN_N58_PLAN_PACK_SLOTS],uint8_t *expanded,
    struct ln_n58_drain_terminal2_work *,struct ln_n58_drain_plan_view *,uint8_t *records,uint8_t *context);
#endif
