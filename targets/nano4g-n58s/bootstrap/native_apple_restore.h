#ifndef LINNET_N58_NATIVE_APPLE_RESTORE_H
#define LINNET_N58_NATIVE_APPLE_RESTORE_H
#include "recovery_region.h"
#include "recovery_installation.h"
#include "recovery_load.h"
enum ln_n58_apple_restore_phase {
    LN_N58_APPLE_RESTORE_SCAN=1,LN_N58_APPLE_RESTORE_PROBE,LN_N58_APPLE_RESTORE_ERASE,
    LN_N58_APPLE_RESTORE_BLANK,LN_N58_APPLE_RESTORE_PREPARE,LN_N58_APPLE_RESTORE_PROGRAM,
    LN_N58_APPLE_RESTORE_VERIFY,LN_N58_APPLE_RESTORE_IDLE,LN_N58_APPLE_RESTORE_DONE,
    LN_N58_APPLE_RESTORE_FAILED
};
struct ln_n58_apple_restore_io {
    void *context;
    enum ln_n58_recovery_read_result (*read)(void *,unsigned,unsigned,uint8_t *,unsigned);
    enum ln_n58_recovery_read_result (*erase)(void *,unsigned);
    enum ln_n58_recovery_read_result (*program)(void *,unsigned,unsigned,const uint8_t *,unsigned);
    enum ln_n58_recovery_read_result (*idle)(void *);
};
struct ln_n58_apple_restore_work {
    struct ln_n58_recovery_root expected;
    struct ln_n58_recovery_region region;
    struct ln_sha256 physical;
    uint8_t raw[4352],encoded[4352],logical[1536],projection[4096];
};
struct ln_n58_apple_restore {
    struct ln_n58_apple_restore_io io;
    struct ln_n58_apple_restore_work *work;
    uint8_t *prefix;
    uint8_t closed_sha256[32],apple_sha256[32],preimage_sha256[4][32];
    uint32_t epoch,deadline,phase,error,row,target,verified,physical_bytes,prefix_bytes;
    bool started,active,complete,unsafe_latched;
};
/* Native callback-only restoration after independently verified CLOSED media.
 * This codec/controller supplies no physical grant. The backend must retain
 * the completed native close, fresh stock audits, exact INS2/R, exclusive
 * scratch and phase/row/byte fences for this exact controller lifetime.
 *
 * Re-inventory all four complete blocks, requiring the SAME pristine CLOSED
 * Root and authenticated bootstrap/three Apple prefixes. Compare/cache all
 * three Apple images. Recheck each complete preimage and cache before erase.
 * Restore primary first; only after its complete independent verification may
 * a secondary be erased. At least one complete authenticated Apple copy thus
 * survives every accepted erase/program boundary. No Root metadata is copied.
 * Every output block contains the Apple image and canonical logical zero tail.
 * One failed/uncertain callback consumes the job; no retry or reset is issued.
 * DONE means four verified boot blocks, not Apple startup or file cleanup.
 * Inputs and workspace are disjoint CPU memory, retained until hardware idle. */
bool ln_n58_apple_restore_begin(struct ln_n58_apple_restore *,
    const struct ln_n58_recovery_installation *,const struct ln_n58_recovery_region *,
    const struct ln_n58_apple_restore_io *,uint8_t *prefix,unsigned prefix_capacity,
    struct ln_n58_apple_restore_work *,uint32_t epoch,uint32_t now,uint32_t timeout_us);
bool ln_n58_apple_restore_poll(struct ln_n58_apple_restore *,uint32_t now);
#endif
