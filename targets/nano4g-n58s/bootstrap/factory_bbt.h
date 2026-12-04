#ifndef LINNET_N58_FACTORY_BBT_H
#define LINNET_N58_FACTORY_BBT_H
#include <stdbool.h>
#include <stdint.h>
/* Read-only negative filter for the observed DEVICEINFOBBT record profile.
 * Input is a complete, independently ECC-admitted 4096-byte page and its ten
 * protected metadata bytes. The factory record itself is never rewritten.
 * This filter cannot grant allocation, program or erase authority. */
struct ln_n58_factory_bbt {
    uint32_t blocks,bitmap_bytes,record_block,reserved_count,excluded_count;
    uint8_t header[56],bitmap[1024];
    uint32_t seal;
};
/* Buffers must be disjoint. Invalid ordinary input clears the output; invalid
 * pointer bounds/overlap leave it untouched. Never use output after false. */
bool ln_n58_factory_bbt_decode(const uint8_t data[4096],const uint8_t metadata[10],
    unsigned blocks,unsigned record_block,struct ln_n58_factory_bbt *out);
/* Invalid records and out-of-range blocks are excluded. False means only that
 * the factory record did not exclude it; live VFL/FTL ownership still decides. */
bool ln_n58_factory_bbt_excluded(const struct ln_n58_factory_bbt *record,unsigned block);
bool ln_n58_factory_bbt_any_excluded(const struct ln_n58_factory_bbt *record,const uint16_t *blocks,unsigned count);
#ifdef LINNET_N58_DEVICE_VFL
bool ln_n58_factory_bbt_pins_valid(const struct ln_n58_factory_bbt *record,const uint8_t pins[1024]);
#endif
#endif
