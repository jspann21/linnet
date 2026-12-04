#ifndef LINNET_N58_RECOVERY_DRAIN_ROOT_H
#define LINNET_N58_RECOVERY_DRAIN_ROOT_H
#include "recovery_drain_plan.h"
struct ln_n58_drain_root_work {
    struct ln_n58_recovery_root genesis,parent,child,normalized;
    uint8_t genesis_wire[4096],projection[4096],normalized_wire[4096];
};
/* CPU-only deterministic DRAIN genesis. Complete source bytes are rechecked
 * against the sealed plan before deriving its identity. No physical admission,
 * publication, NAND callbacks, terminal realization or CLOSED authority exists.
 * Keep every input exclusively retained and disjoint from work/output. Output
 * remains unchanged on refusal; scratch is disposable. */
bool ln_n58_drain_root_genesis(const struct ln_n58_drain_plan_view *,
    const uint8_t context[4096],struct ln_n58_drain_root_work *,uint8_t out[4096]);
/* Validate ONE GC edge from an independently recovered immediate parent.
 * The caller must establish that parent's physical selection/quorum and carry
 * the exact D0 frame, plan, map and context in every reconstructed victim.
 * This cannot authenticate a fabricated history or establish physical copies,
 * capacity, erase completion, Apple readiness, or permission to touch a victim.
 * Stable->INTENT names one victim/incarnation1 and a domain-derived operation;
 * INTENT->stable preserves that operation and names the exact parent digest.
 * Only those six maintenance fields may differ from deterministic D0. */
bool ln_n58_drain_root_gc_edge(const struct ln_n58_drain_plan_view *,
    const uint8_t context[4096],const uint8_t genesis[4096],
    const uint8_t parent[4096],const uint8_t child[4096],
    struct ln_n58_drain_root_work *);
#endif
