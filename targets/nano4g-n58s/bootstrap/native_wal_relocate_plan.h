#ifndef LINNET_N58_NATIVE_WAL_RELOCATE_PLAN_H
#define LINNET_N58_NATIVE_WAL_RELOCATE_PLAN_H
#include "services/storage/fat32.h"

#define LN_N58_RELOCATE_CLUSTERS 512u
#define LN_N58_RELOCATE_METADATA 32u
/* Read-only preparation, with no allocation, block write, flush, reservation,
 * maintenance or NAND authority. io polls the SAME complete MEDIA-relative
 * 4096-byte read until terminal (0 pending, 1 complete, negative failure).
 * Retain an exclusively mounted, idle, fully proven FAT context and the native
 * Root/BASE/lease owner throughout. The caller independently fences that owner.
 *
 * Restricted to mirrored FAT32 with one aligned 4096-byte cluster per page.
 * The destination is a contiguous FAT-free run in ONE global 512-page group;
 * global_media_first, not the FAT partition origin, determines that boundary.
 * Metadata afterimages preserve every other byte, keep both FATs clean, switch
 * only the original directory entry's first cluster, and free the old chain.
 * Same-size replacement leaves the free-cluster count unchanged. FSInfo hints
 * into the new allocation become unknown. Every changed page retains its
 * complete before-image digest for independent revalidation before commit.
 *
 * Complete is a sealed PLAN only. Payload must first be copied and fully
 * verified under exclusive ownership without changing FAT. Revalidate every
 * before-image after fresh recovery/new lease, then publish all afterimages
 * with ONE sparse metadata HEAD. Do not expose intermediate FAT writes or
 * ordinary flush acknowledgments. No executor, map rebind or USB API exists.
 * ZERO once before begin; cancel only after draining a pending read. */
struct ln_n58_relocate_plan {
    const struct ln_fat32 *fat;
    struct ln_fat32_file file;
    int (*read)(void *,uint32_t,uint8_t *);
    void *context;
    uint32_t global_media_first,count,destination,source[LN_N58_RELOCATE_CLUSTERS];
    uint32_t metadata_pages[LN_N58_RELOCATE_METADATA],metadata_count;
    uint8_t before_sha256[LN_N58_RELOCATE_METADATA][32],after_sha256[32],fat_sha256[32];
    uint32_t phase,index,cluster,candidate,run,cache_page[2],cache_valid[2];
    uint32_t edit_mirror,edit_index,fsinfo_index;
    int error;
    bool started,active,complete;
    _Alignas(32) uint8_t cache[2][4096];
    _Alignas(32) uint8_t metadata[LN_N58_RELOCATE_METADATA][4096];
};
bool ln_n58_relocate_plan_begin(struct ln_n58_relocate_plan *,const struct ln_fat32 *,
    const struct ln_fat32_file *,uint32_t global_media_first,
    int (*read)(void *,uint32_t,uint8_t *),void *context,unsigned metadata_limit);
/* At most one read callback per poll; no read retries after failure. */
void ln_n58_relocate_plan_poll(struct ln_n58_relocate_plan *);
/* Recheck the sealed complete plan and retained FAT context before borrowing
 * its vector. This supplies no current Root/lease or destination-data proof. */
bool ln_n58_relocate_plan_valid(const struct ln_n58_relocate_plan *);
#endif
