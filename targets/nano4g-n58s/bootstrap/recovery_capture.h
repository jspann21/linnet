#ifndef LINNET_N58_RECOVERY_CAPTURE_H
#define LINNET_N58_RECOVERY_CAPTURE_H
#include "recovery_installation.h"
#include "recovery_root_scan.h"
#include "volume_source.h"
#include "boot/include/sha256.h"
struct ln_n58_recovery_capture {
    struct ln_n58_recovery_policy policy;
    struct ln_sha256 hash;
    struct ln_n58_recovery_slice *slices;
    uint32_t epoch,mapping_epoch,media_first,media_pages,capacity,count,copied,error;
    bool active,complete,provisional;
};
/* Capture is allowed only from a selected CLOSED/STABLE/all3 pristine Root4
 * and the same installation's exact immutable R. Root RAM epoch and mapper RAM
 * epoch are distinct fences. Caller first freezes all filesystem/mapper owners,
 * establishes a strict fresh legacy mount and authenticates the descriptor.
 * New OPEN nonce is owned/fresh for this operation, never a unit constant.
 * No capture result grants pins, raw writes, OPEN publication or a boot lease.
 * CPU buffers remain exclusively owned until finish. ZERO once after reset. */
bool ln_n58_recovery_capture_begin(struct ln_n58_recovery_capture *capture,
    const struct ln_n58_recovery_root_scan *head,
    const struct ln_n58_recovery_installation *installation,const uint8_t nonce[32],
    uint32_t mapping_epoch,struct ln_n58_recovery_slice *slices,unsigned capacity);
/* Distinct read-only initial-install observation. The caller retains a native
 * canonical proposal, complete fresh original ADM1 and all four independent
 * boot-block scans proving authentic Apple prefixes and entirely erased tails.
 * There is no selected Root or fabricated root_scan. This nonce identifies the
 * observation, never an OPEN lease. The provisional result is expressly denied
 * by normal pool/namespace admission and cannot replace the CLOSED entry above. */
bool ln_n58_recovery_capture_proposal_begin(struct ln_n58_recovery_capture *capture,
    const struct ln_n58_recovery_root *proposal,
    const struct ln_n58_recovery_installation *installation,const uint8_t nonce[32],
    uint32_t epoch,uint32_t mapping_epoch,struct ln_n58_recovery_slice *slices,unsigned capacity);
/* Feed only R FILE DATA, in exact file-offset order, directly from successful
 * volume_read512_source results. Directory/FAT reads are not file data. Each
 * input supplies512 verified bytes, except count truncates the last file sector.
 * Logical source pages must lie in Root's admitted outer media view. Adjacent
 * slices within the same physical decoded page coalesce. Fragmented files that
 * exceed1024 slices are explicitly unsupported. Source/data are not authority
 * without the frozen native read and later physical mapped-image readback. */
bool ln_n58_recovery_capture_add(struct ln_n58_recovery_capture *capture,uint32_t epoch,
    uint32_t file_offset,const struct ln_n58_volume_source *source,
    const uint8_t data[512],unsigned count);
/* Complete ordered SHA must match installation R; canonical table encode then
 * validates physical bounds/disjoint slices/coverage. Returns its exact byte
 * size or0. Table remains unchanged on failure. Read it back through the mapped
 * loader and pin whole erase blocks across EVERY writer before map publication.
 * This capture neither publishes map fragments nor changes the CLOSED Root. */
unsigned ln_n58_recovery_capture_finish(struct ln_n58_recovery_capture *capture,uint32_t epoch,
    uint8_t *table,unsigned table_capacity);
#endif
