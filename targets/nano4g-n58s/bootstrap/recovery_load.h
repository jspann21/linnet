#ifndef LINNET_N58_RECOVERY_LOAD_H
#define LINNET_N58_RECOVERY_LOAD_H
#include "recovery_installation.h"
#include "recovery_root_scan.h"
enum ln_n58_recovery_read_result {
    LN_N58_RECOVERY_READ_IDLE=1,LN_N58_RECOVERY_READ_FAILED=2,LN_N58_RECOVERY_READ_UNCERTAIN=3
};
/* Synchronous complete physical-page read. IDLE guarantees DMA/controller idle
 * and exactly physical_bytes supplied to raw. FAILED also guarantees idle.
 * UNCERTAIN (or any unknown status) latches unsafe and permits no further read.
 * Caller owns fresh controller/geometry/physical-source admission, with no
 * other NAND or DMA owner. The callback may not modify table, head, descriptor,
 * source, destination or work. No vendor implementation or raw writer is used. */
struct ln_n58_recovery_source {
    enum ln_n58_recovery_read_result (*read)(void *context,unsigned ce,uint32_t row,
        uint8_t *raw,unsigned physical_bytes);
    void *context;
    uint32_t epoch;
    bool active,unsafe_latched;
};
struct ln_n58_recovery_load_work {
    uint8_t raw[4352] __attribute__((aligned(32)));
    uint8_t data[4096];
};
struct ln_n58_recovery_load_result {
    uint32_t error,completed_slices,copied_bytes,corrected_bits;
    bool complete;
    struct ln_image_info image;
};
/* OPEN-only physical map loader. The highest Root4 was selected independently
 * before map assembly. An invalid/missing current map/R never chooses an older
 * Root, FAT, Apple or OS. Canonical table is hash-bound again before any read.
 * Exact R is assembled only into the existing08800000 staging reservation,
 * bounded by the existing4MiB window and the stricter1MiB R payload budget.
 * Result.complete is set only after complete SHA and standard LNOS validation.
 * Partial staging on error is never executable. This function neither copies
 * into executable resident memory nor transfers control. Caller exclusively
 * owns all buffers until return; source is ZERO once after hardware reset and
 * bound to the same live RAM epoch as head. No region/admission/pin lease or
 * persistent recovery implementation is supplied by the callback interface. */
bool ln_n58_recovery_load(const struct ln_n58_recovery_installation *installation,
    const struct ln_n58_recovery_root_scan *head,const uint8_t *table,unsigned table_bytes,
    struct ln_n58_recovery_source *source,uint8_t *staging,unsigned staging_bytes,
    struct ln_n58_recovery_load_work *work,struct ln_n58_recovery_load_result *result);
#endif
