#ifndef LINNET_N58_VOLUME_CHECKPOINT_H
#define LINNET_N58_VOLUME_CHECKPOINT_H
#include "native_wal_baseline.h"
/* Read-only INITIAL BASE producer from the actual exclusively frozen mapper.
 * Requires exact current mapper epoch, all existing completed admission/audits,
 * and the exact INIT preparation's evidence SHA. There is no caller-supplied
 * map, free set, control record or diagnostic digest. No NAND/USB I/O occurs.
 * This is BEFORE the first native mutation; it emits an empty committed overlay
 * over the exact admitted INIT data units. Ordinary controllers stay untouched.
 * All original opaque4096-byte control/VFL bytes are retained. Factory views
 * include original full-page hashes; they are not invented original raw pages.
 * This CPU-only function does not capture original referenced control pages.
 * The INITIAL recovery owner follows it with volume_initial reference capture
 * before first BASE publication. Future close maintenance MUST require that
 * complete set durably preserved before rewriting any original controller.
 * ACTIVE legacy checkpoint/close remains separate and unimplemented.
 * Explicit LINNET_N58_WAL_BASELINE_CANDIDATE + audit builds only; otherwise0.
 * Own/disjoint destination/work/policy/INIT/pins, frozen foreground boundary.
 * Returns complete canonical length only after full baseline/overlay validation
 * and rechecking live evidence. Failure may leave PARTIAL scratch; never persist
 * or interpret it. No program/erase/write/flush/ACK permission is conferred. */
unsigned ln_n58_volume_checkpoint(uint32_t epoch,const struct ln_n58_wal_policy *policy,
    const uint8_t init[4096],const struct ln_n58_recovery_pins *pins,
    struct ln_n58_wal_baseline_work *work,uint8_t *out,unsigned capacity);
#endif
