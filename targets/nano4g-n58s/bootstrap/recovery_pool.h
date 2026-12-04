#ifndef LINNET_N58_RECOVERY_POOL_H
#define LINNET_N58_RECOVERY_POOL_H
#include "recovery_capture.h"
#include "recovery_context.h"
#include "recovery_pins.h"
#include "volume_evidence.h"
struct ln_n58_recovery_pool_work {
    uint8_t canonical[4096],projection[4096];
    struct ln_n58_context_unit units[80];
};
/* Pure INIT preparation from the NATIVE-OWNED volume_evidence output, never a
 * host-supplied diagnostic or saved unit map. Source is fresh CLOSED/STABLE,
 * all3 pristine, with exact source identity. Capture and volume evidence have
 * the same independently frozen mapper epoch (distinct from Root RAM epoch).
 * Validate exact capture/table/pins and baseline geometry/control/VFL/factory
 * hashes. Exclude a WHOLE virtual free block if ANY of its physical units is
 * R-pinned. Select seven metadata virtual blocks and all remaining data blocks
 * deterministically from the admitted free list. Require at least eight.
 * Every physical unit/virtual ID comes from discovery, not an attached unit.
 * A cryptographically bound record does NOT prove its hardware provenance.
 * This API emits no I/O and grants no allocation/program/erase authority. Fresh
 * descriptor/region/Apple-backup admission, mapped R readback, all-owner freeze
 * and enforced pins, all3 map/context/OPEN barriers and actual NativeWAL writer
 * remain missing. No startup/USB caller invokes this helper. Output is unchanged
 * on rejection; scratch may change. All buffers remain exclusively disjoint.
 * Two-CE Root placement remains explicitly unsupported, even if evidence/map
 * codecs accept its syntax. Capacity includes context and repeated Root space. */
bool ln_n58_recovery_pool_prepare(const struct ln_n58_recovery_root_scan *head,
    const struct ln_n58_recovery_capture *capture,const struct ln_n58_recovery_reference *reference,
    const uint8_t *table,unsigned bytes,const struct ln_n58_recovery_pins *pins,
    const uint8_t evidence[1024],unsigned torn_per_record,struct ln_n58_recovery_pool_work *work,
    uint8_t context[4096]);
/* Native-owned entry: obtain evidence directly from the still-live mapper,
 * then prepare INIT for its current checkpoint. The stock owner can advance
 * the checkpoint while CLOSED. Geometry, factory hashes, authenticated Root
 * and recovery pins must still match. The namespace writer independently
 * rechecks this evidence before publishing. */
bool ln_n58_recovery_pool_from_volume(const struct ln_n58_recovery_root_scan *head,
    const struct ln_n58_recovery_capture *capture,const struct ln_n58_recovery_reference *reference,
    const uint8_t *table,unsigned bytes,const struct ln_n58_recovery_pins *pins,
    unsigned torn_per_record,struct ln_n58_recovery_pool_work *work,uint8_t context[4096]);
#endif
