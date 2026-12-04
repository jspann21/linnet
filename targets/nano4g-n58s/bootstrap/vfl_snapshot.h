#ifndef LINNET_N58_VFL_SNAPSHOT_H
#define LINNET_N58_VFL_SNAPSHOT_H
#include <stdbool.h>
#include <stdint.h>
/* Read-only evidence for a complete eight-replica VFL group. The caller must
 * independently admit ECC, checksums, geometry and row binding before passing
 * valid=true. Agreement covers all 4 KiB and all ten protected metadata bytes,
 * including bytes outside the mapper's meaningful 2 KiB prefix. */
struct ln_n58_vfl_snapshot {
    uint8_t data[4096],metadata[10],reserved[2];
    uint32_t first_row,next,valid_mask,failed_mask,conflict,seal;
};
void ln_n58_vfl_snapshot_begin(struct ln_n58_vfl_snapshot *group,uint32_t first_row);
void ln_n58_vfl_snapshot_page(struct ln_n58_vfl_snapshot *group,uint32_t row,
    bool valid,const uint8_t data[4096],const uint8_t metadata[10]);
void ln_n58_vfl_snapshot_finish(struct ln_n58_vfl_snapshot *group);
/* At least five agreeing admitted replicas, all eight positions observed,
 * and an intact RAM seal. This is not erase/program/ownership authority. */
bool ln_n58_vfl_snapshot_valid(const struct ln_n58_vfl_snapshot *group);
#ifdef LINNET_N58_DEVICE_VFL
/* Check the selected one-way spare table before authorizing media. Optional
 * pins are the verified Recovery file's physical block bitmap for this die. */
bool ln_n58_vfl_media_layout(const uint8_t data[4096],unsigned blocks,unsigned usable,
    const uint8_t *pins);
#endif
#endif
