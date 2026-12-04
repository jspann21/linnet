#ifndef LINNET_N58_RECOVERY_MAP_PUBLISH_H
#define LINNET_N58_RECOVERY_MAP_PUBLISH_H
#include "recovery_root_scan.h"
#include "recovery_scan.h"
#include "journal_publish.h" /* Shared physical action/event vocabulary only. */
struct ln_n58_recovery_map_work {
    _Alignas(32) uint8_t canonical[4096],projection[4096],frame[1536],raw[4352];
};
struct ln_n58_recovery_map_publish {
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    const uint8_t *table;
    struct ln_n58_recovery_map_work *work;
    uint8_t claim[32],head_sha256[32],expected[32],erased[32];
    uint32_t epoch,phase,error,sequence,member,index,ordinal,capacity,physical_bytes;
    uint32_t append[3],verified[3],source_page[3][LN_N58_RECOVERY_MAP_FRAGMENTS];
    bool active,unsafe_latched;
};
/* Pure CLOSED preparation coordinator; never invoke the v3 Root publisher with
 * Root4 projections. All native FS/FTL/VFL/bad-block/USB/update owners must first
 * freeze, admit exact R readback and hold whole-block pins. claim belongs to
 * that fresh owned admission, never host-supplied hardware attestations.
 * This API supplies NONE of that admission, pins, raw I/O or write permission.
 * Source must be a complete CLOSED/STABLE/all3-pristine Root4 inventory.
 * prepared is a second complete namespace scan for this proposal, either exact
 * complete table or MISSING with partial fragments. Every present fragment is
 * compared against the independently validated proposal; CRC alone is not enough.
 * Old/orphan/torn pages count in the SAME high-water suffix as the Root scan.
 * Missing/corrected fragments append; existing pristine copies are freshly read
 * back as exact complete physical Boot-BCH pages. Space reserves all missing
 * attempts, all three INIT-context fragments, the later OPEN record and a full
 * K_R+3 reclamation rotation with another Root publication budget afterward.
 * ZERO once per hardware reset. Buffers stay exclusively owned until idle.
 * A completed result means all3 exact map replicas+idle, NOT an OPEN Root or ACK. */
bool ln_n58_recovery_map_publish_begin(struct ln_n58_recovery_map_publish *publisher,
    const struct ln_n58_recovery_root_scan *head,const struct ln_n58_recovery_scan *prepared,
    const uint8_t *proposal,unsigned bytes,const uint8_t claim[32],unsigned torn_per_record,
    struct ln_n58_recovery_map_work *work);
struct ln_n58_relocate_map;
/* Separate ACTIVE preparation, only from the retained verified canonical R
 * capture. The unchanged authoritative old Root/map remain pristine all3.
 * All new map replicas+idle MUST precede root_rebind_begin, which independently
 * inventories them. Retain both pin sets; no Root/INIT/Boot/ownership change,
 * raw program authority or generic OPEN-map publication is supplied here. */
bool ln_n58_recovery_map_publish_active_begin(struct ln_n58_recovery_map_publish *,
    const struct ln_n58_recovery_root_scan *,const struct ln_n58_recovery_scan *old_maps,
    const struct ln_n58_recovery_scan *proposed,const struct ln_n58_relocate_map *,
    const uint8_t claim[32],unsigned torn_per_record,struct ln_n58_recovery_map_work *);
bool ln_n58_recovery_map_publish_action(const struct ln_n58_recovery_map_publish *publisher,
    struct ln_n58_root_action *action);
/* Same exact sequence/claim/member/tail-ordinal/physical-size fencing as the
 * Root3 coordinator, but payloads are MAP FRAGMENTS. Backend stages work.raw
 * into its separately admitted uncached DMA allocation and executes a sequence
 * at most once. PROGRAM completion is never a substitute for raw readback.
 * UNCERTAIN quarantines state/work until hardware reset. No erase is emitted. */
bool ln_n58_recovery_map_publish_observe(struct ln_n58_recovery_map_publish *publisher,
    const struct ln_n58_root_event *event);
#endif
