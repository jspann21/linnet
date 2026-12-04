#ifndef LINNET_N58_NATIVE_WAL_BASELINE_H
#define LINNET_N58_NATIVE_WAL_BASELINE_H
#include "native_wal_state.h"
#include "factory_bbt.h"
#define LN_N58_WAL_BASELINE_SECTIONS 12u
#define LN_N58_WAL_BASELINE_CHANGED 1u
#define LN_N58_WAL_BASELINE_REFERENCES 2u
struct ln_n58_wal_baseline_work {
    uint8_t owner[8192];
    struct ln_n58_factory_bbt factory[4];
};
struct ln_n58_wal_baseline {
    const uint8_t *wire,*section[12];
    const struct ln_n58_wal_policy *policy;
    const struct ln_n58_wal_baseline_work *work;
    uint32_t bytes,size[12],entries[12],usable,logical,logs,free_count,sequence,flags;
    uint8_t mapping_sha256[32];
    struct ln_n58_wal_state_view overlay;
};
struct ln_n58_wal_baseline_source {
    /* sequence is the exact log USN or the closed base's tail boundary. */
    uint32_t lpn,sequence,row;
    uint16_t virtual_block,page;
    uint8_t ce,closed,reserved[2];
};
/* Private canonical full BASE grammar, not a physical write lease.
 * Immutable original control/VFL/factory views bind exact INIT hashes; current
 * baseline maps/log winners/ownership/free list are complete and cross-checked.
 * Optional original referenced-control pages retain ALL4096 bytes+metadata for
 * lossless future close maintenance. Original controllers may NOT be erased or
 * rewritten before that complete set is durably preserved by the native owner.
 * Source root/header/BASE full SHA, independent fresh factory/physical admission,
 * all-owner pins and actual committed data LPN/USN/ECC/readability remain separate.
 * Parsed factory views are NEVER a reconstruction of opaque original raw pages.
 * Sections11/12 are explicitly EMPTY until native VFL shadow/retirement grammar
 * is implemented; no flags or reserved bytes silently admit that future state.
 * No I/O, mutation/erase/GC/flush/ACK/execution admission; no startup/USB caller.
 * Caller exclusively retains policy, INIT, BASE, pins and work while using view.
 * All buffers disjoint. Reject preserves view; work may change. A decoded view
 * still needs actual native data inventory and complete physical admission. */
bool ln_n58_wal_baseline_decode(const struct ln_n58_wal_policy *policy,const uint8_t init[4096],
    const struct ln_n58_recovery_pins *pins,const uint8_t *wire,unsigned bytes,
    struct ln_n58_wal_baseline_work *work,struct ln_n58_wal_baseline *view);
/* Historical equality proof for initial/no-quorum recovery. Recompute the
 * original MAP2 digest from complete decoded current reconstruction, using
 * ONLY the saved ADM1 epoch-bearing header, and compare every original free
 * tuple/control/VFL/factory row. Require zero native membership/append. The
 * freshly reconstructed BASE may have a new RAM epoch. This is CPU equality,
 * not a physical scan, blank-unit proof, INITIAL Root grant or write admission.
 * Retain all validated inputs unchanged; native owner separately discovers
 * original state while excluding ONLY the exact authenticated INIT pool. */
bool ln_n58_wal_baseline_original(const struct ln_n58_wal_baseline *baseline,
    const uint8_t init[4096]);
/* Cross-check another complete overlay under the SAME baseline (e.g.highest
 * selected head). This validates physical/free/VFL/factory/metadata/pin bounds,
 * not actual data availability or the bad-block/allocator mutation lifecycle. */
bool ln_n58_wal_baseline_overlay(const struct ln_n58_wal_baseline *baseline,
    const struct ln_n58_recovery_pins *pins,const uint8_t *wire,unsigned bytes,
    struct ln_n58_wal_state_view *view);
/* Exact old baseline read lookup. Missing observed base/log data stays an ERROR,
 * even when a historical reservation exists. Never invent readable zero bytes.
 * Caller separately checks full media BCH and exact LPN/USN/type40/41 after I/O.
 * Media partition bounds and512-byte API offsets remain the I/O owner's job. */
bool ln_n58_wal_baseline_lookup(const struct ln_n58_wal_baseline *baseline,uint32_t lpn,
    struct ln_n58_wal_baseline_source *source);
/* A sequence collision also requires a physically resolvable BASE or log winner. */
bool ln_n58_wal_baseline_matches_sequence(const struct ln_n58_wal_baseline *baseline,uint32_t lpn,uint32_t sequence);
/* Resolve a virtual erase group through the retained validated VFL/factory
 * view. Read-only geometry lookup; no current ownership or write permission.
 * The view and all its decoded inputs remain exclusively retained. */
bool ln_n58_wal_baseline_physical(const struct ln_n58_wal_baseline *baseline,
    unsigned ce,unsigned virtual_block,uint16_t *physical_block);
bool ln_n58_wal_baseline_group_pinned(const struct ln_n58_wal_baseline *baseline,
    const struct ln_n58_recovery_pins *pins,unsigned virtual_block);
/* Fold the exact selected complete overlay into the next full BASE snapshot.
 * Preserve every other section byte, including opaque original references.
 * Rebuild canonical directory/length/overlay baseline binding and all CRCs;
 * complete decoder verifies the result before returning its length. This is
 * CPU-only serialization, NOT proof that the supplied overlay is the selected
 * head, that committed data exists, or that a new lease may be published.
 * Same exclusive validated baseline contract; destination/work disjoint from
 * every input. Failure leaves partial scratch; caller must discard it. */
unsigned ln_n58_wal_baseline_fold(const struct ln_n58_wal_baseline *baseline,
    const struct ln_n58_recovery_pins *pins,const uint8_t init[4096],
    const uint8_t *overlay,unsigned overlay_bytes,struct ln_n58_wal_baseline_work *work,
    uint8_t *out,unsigned capacity);
/* Preserve the complete original controller references in an otherwise exact
 * BASE. CPU serialization only: the native owner must independently double-read
 * every record in canonical reference order and retain a full-stream digest.
 * Workspace may reuse baseline.work after full revalidation; all other inputs
 * remain disjoint. references may be staged at
 * precisely out + baseline.bytes - 4; no other overlap with out is accepted.
 * Failure leaves partial output, never persist it. This grants no legacy
 * checkpoint/control rewrite, DRAIN transition, erase or Apple admission. */
unsigned ln_n58_wal_baseline_references(const struct ln_n58_wal_baseline *baseline,
    const struct ln_n58_recovery_pins *pins,const uint8_t init[4096],
    const uint8_t *references,unsigned count,struct ln_n58_wal_baseline_work *work,
    uint8_t *out,unsigned capacity);
#endif
