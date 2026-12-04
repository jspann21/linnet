#ifndef LINNET_N58_RECOVERY_ROOT_PUBLISH_H
#define LINNET_N58_RECOVERY_ROOT_PUBLISH_H
#include "recovery_root_scan.h"
#include "recovery_scan.h"
#include "recovery_checkpoint.h"
#include "recovery_context_scan.h"
#include "journal_publish.h" /* Action/event vocabulary, never its v3 projection. */
struct ln_n58_wal_publish;
struct ln_n58_recovery_root_publish_work {
    _Alignas(32) uint8_t canonical[4096],projection[4096],frame[1536],raw[4352];
};
struct ln_n58_recovery_root_publish {
    struct ln_n58_recovery_root desired;
    struct ln_n58_recovery_root_publish_work *work;
    uint8_t claim[32],digest[32],expected[32],erased[32];
    uint32_t epoch,phase,error,sequence,member,ordinal,capacity,required,verified;
    uint32_t source_page[3],append[3];
    bool active,unsafe_latched,already_applied;
};
/* Pure Root4 publication sequence, not a native write lease or semantic ACK.
 * Independent descriptor/region/prefix/factory/VFL/controller admission, frozen
 * all-owner whole-block pins, exact R readback and any image/WAL flush remain
 * mandatory native-owner prerequisites. No USB-provided status/digest is proof.
 * All buffers stay exclusively owned. ZERO once after hardware reset.
 * CLOSED->OPEN requires a FRESH complete pristine all3 inventory of the exact
 * proposed map AND INIT context, matching nonce/reference/installation/R and
 * exact original legacy context/controls/VFL. This is AFTER both replications,
 * with updated consumed high waters, before first OPEN copy. Existing OPEN
 * semantic/GC transitions require current map AND context pristine all3.
 * INIT->DRAIN requires all3 current INIT and all3 proposed DRAIN before its
 * first semantic Root. DRAIN freezes new Boot changes; close is still refused.
 * INTENT same-head repair verifies its two non-victims and both dependencies.
 * GC close requires the exact head-bound variable-prefix checkpoint audit,
 * current source locations/high waters, and remaining close attempt budget.
 * OPEN GC carries K_R+3; CLOSED GC uses K0. Repeated publication also reserves
 * a next Root attempt budget after a whole GC rotation. OPEN-to-CLOSED is REFUSED until actual NativeWAL
 * dissolution and fresh legacy-FAT exact-R close barriers have an owner.
 * All3 Root copies+idle still do not establish ordinary admission by themselves. */
bool ln_n58_recovery_root_publish_begin(struct ln_n58_recovery_root_publish *publisher,
    const struct ln_n58_recovery_root_scan *source,const uint8_t desired[4096],
    const uint8_t claim[32],unsigned torn_per_record,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *current_context,const struct ln_n58_context_scan *proposed_context,
    const struct ln_n58_recovery_checkpoint *checkpoint,
    struct ln_n58_recovery_root_publish_work *work);
/* Resume from the stock owner's current checkpoint. The native owner supplies
 * fresh mapper evidence. The replicated INIT must carry those exact bytes. */
bool ln_n58_recovery_root_publish_open_begin(struct ln_n58_recovery_root_publish *publisher,
    const struct ln_n58_recovery_root_scan *source,const uint8_t *desired,const uint8_t *claim,
    unsigned torn_per_record,const struct ln_n58_recovery_scan *maps,const struct ln_n58_context_scan *context,
    struct ln_n58_recovery_root_publish_work *work,const uint8_t *evidence);
/* The ONLY INITIAL->ACTIVE path. Requires the same epoch's completed initial
 * NativeWAL publisher: all3 complete BASE copies, all3 leases and final idle,
 * unchanged INIT2/BASE/policy, no data/Boot mutation or reclamation. Desired is
 * an exact source clone with next generation/operation and ACTIVE, retaining
 * every image, control, map, media unit and discovered USB block size. This
 * starts Root publication; no ACK/mutation is permitted until all3 Roots and
 * final idle complete. Fresh physical admission/freeze/pins remain mandatory. */
bool ln_n58_recovery_root_activate_begin(struct ln_n58_recovery_root_publish *publisher,
    const struct ln_n58_recovery_root_scan *source,const uint8_t desired[4096],
    const uint8_t claim[32],unsigned torn_per_record,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,const struct ln_n58_wal_publish *initial_lease,
    struct ln_n58_recovery_root_publish_work *work);
struct ln_n58_wal_mount;
struct ln_n58_relocate_map;
/* Narrow ACTIVE map replacement after canonical file relocation/drain. Both
 * OLD and NEW exact maps must already be fully inventoried pristine in ALL3
 * secondary tails under this unchanged Root, before the FIRST new Root copy.
 * Consume the retained same-epoch exact-R/closed-BASE/new-pin proof. Desired
 * may change ONLY map reference and next generation/operation linkage; every
 * Boot/slot/INIT/control/mount/ownership field remains an exact source clone.
 * The native owner retains BOTH pin sets and separately freezes/admit hardware.
 * No physical write authority, generic map change or post-cut retry exists. */
bool ln_n58_recovery_root_rebind_begin(struct ln_n58_recovery_root_publish *,
    const struct ln_n58_recovery_root_scan *,const uint8_t desired[4096],const uint8_t claim[32],
    unsigned torn_per_record,const struct ln_n58_recovery_scan *old_maps,
    const struct ln_n58_recovery_scan *new_maps,const struct ln_n58_context_scan *,
    const struct ln_n58_relocate_map *,struct ln_n58_recovery_root_publish_work *);
/* Separate recovered-INITIAL activation, for a cold start after the first
 * lease became durable. It consumes the actual complete pristine all3 BASE/
 * lease mount proof, never a fabricated completed publisher or host flag.
 * Same fresh Root/map/INIT epoch, immutable Boot/slots and physical owner
 * prerequisites as above. No controller I/O, write lease or semantic ACK. */
bool ln_n58_recovery_root_activate_mount_begin(struct ln_n58_recovery_root_publish *publisher,
    const struct ln_n58_recovery_root_scan *source,const uint8_t desired[4096],
    const uint8_t claim[32],unsigned torn_per_record,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,struct ln_n58_wal_mount *mount,
    struct ln_n58_recovery_root_publish_work *work);
bool ln_n58_recovery_root_publish_action(const struct ln_n58_recovery_root_publish *publisher,
    struct ln_n58_root_action *action);
bool ln_n58_recovery_root_publish_observe(struct ln_n58_recovery_root_publish *publisher,
    const struct ln_n58_root_event *event);
#endif
