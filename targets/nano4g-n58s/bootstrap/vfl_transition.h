#ifndef LINNET_N58_VFL_TRANSITION_H
#define LINNET_N58_VFL_TRANSITION_H
#include <stdbool.h>
#include <stdint.h>
#include "factory_bbt.h"
/* Pure preparation for the observed one-way, 4 KiB/128-page VSVFL profile.
 * The caller supplies a complete independently ECC-admitted context, its
 * physical row, the global counter/triplet from a fresh cross-CE admission, and a
 * repeated factory record. This API performs no I/O and grants no writes.
 * In particular it does not prove an erased destination, spare ownership,
 * replica durability, or interrupted-publication recovery. */
struct ln_n58_vfl_change {
    uint32_t blocks,source_row,global_counter;
    uint32_t virtual_block,failed_physical,spare_slot;
    uint32_t destination_ring,destination_page;
    uint32_t controls[3];
};
struct ln_n58_vfl_prepared {
    uint8_t data[4096],metadata[10],reserved[2];
    uint32_t source_crc,factory_seal,source_row,destination_row;
    uint32_t failed_physical,replacement_physical,erase_required,seal;
};
/* Inputs and output must be disjoint. Ordinary rejection clears output;
 * invalid pointer bounds/overlap leave it untouched. Discard after false. */
bool ln_n58_vfl_prepare_remap(const uint8_t data[4096],const uint8_t metadata[10],
    const struct ln_n58_factory_bbt *factory,const struct ln_n58_vfl_change *change,
    struct ln_n58_vfl_prepared *out);
/* Integrity of a prepared software value only; never a maintenance token. */
bool ln_n58_vfl_prepared_valid(const struct ln_n58_vfl_prepared *prepared);
#endif
