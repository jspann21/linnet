#ifndef LINNET_N58_NATIVE_WAL_STATE_H
#define LINNET_N58_NATIVE_WAL_STATE_H
#include "native_wal.h"
#include "recovery_pins.h"
#define LN_N58_WAL_DATA_ERASE 0u
#define LN_N58_WAL_DATA_ACTIVE 1u
#define LN_N58_WAL_DATA_RETIRED 2u
struct ln_n58_wal_data_unit {
    _Alignas(4) uint16_t block;
    uint16_t virtual_block;
    uint8_t ce,phase,append,reserved,committed[16];
};
struct ln_n58_wal_state {
    uint32_t sequence,units;
    uint8_t baseline_sha256[32];
    const struct ln_n58_wal_data_unit *unit;
};
struct ln_n58_wal_state_view {
    const uint8_t *wire;
    uint32_t bytes,sequence,units;
};
/* Private complete OVERLAY syntax only, not full baseline/data/FTL admission.
 * LNN4WST1:128-byte header,24-byte unit records,CRC. All allocated physical
 * data pages are explicitly rooted by committed membership, never plausible
 * metadata. ERASE/RETIRED have no committed data; ACTIVE's committed pages must
 * be below consumed append high water. Actual raw high water/FF/ECC/readback
 * and cross-baseline ownership/free/VFL/factory validation remain mandatory.
 * Every live virtual block lists all4CE once; physical units cannot overlap
 * metadata or immutable-R whole-block pins. RETIRED is detached virtualFFFF;
 * its permanent bad-block/VFL lifecycle is NOT supplied by this codec.
 * Sequence wrap is unsupported. minimum_sequence comes from exact baseline.
 * Native owner supplies the SAME admitted R pins, never a host-created denyset.
 * No I/O/write/erase/reclaim or ACK permission; no startup/USB invocation.
 * All buffers exclusively retained/disjoint; rejection preserves outputs. */
unsigned ln_n58_wal_state_bytes(unsigned units);
bool ln_n58_wal_state_encode(const struct ln_n58_wal_policy *policy,
    const struct ln_n58_recovery_pins *pins,uint32_t minimum_sequence,
    const struct ln_n58_wal_state *state,uint8_t *out,unsigned bytes);
bool ln_n58_wal_state_decode(const struct ln_n58_wal_policy *policy,
    const struct ln_n58_recovery_pins *pins,uint32_t minimum_sequence,const uint8_t baseline_sha256[32],
    const uint8_t *wire,unsigned bytes,struct ln_n58_wal_state_view *view);
/* Exclusively retained validated view, no new authority. Bitmap lookup is a
 * membership query only; caller still verifies exact LPN/USN/type and media BCH. */
bool ln_n58_wal_state_unit(const struct ln_n58_wal_state_view *view,unsigned index,struct ln_n58_wal_data_unit *unit);
bool ln_n58_wal_state_committed(const struct ln_n58_wal_state_view *view,unsigned unit,unsigned page);
#endif
