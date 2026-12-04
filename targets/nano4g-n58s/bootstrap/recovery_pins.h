#ifndef LINNET_N58_RECOVERY_PINS_H
#define LINNET_N58_RECOVERY_PINS_H
#include "recovery_map.h"
/* CPU-only deny set: WHOLE physical erase blocks containing any R byte.
 * No allocation/write/erase permission is created, including outside the set.
 * Filesystem/COW, FTL GC, VFL remap, bad-block, WAL, update and USB owners must
 * each consult the same frozen set before any program, erase, remap or reuse.
 * Those owners and their publication/close barriers are not implemented here. */
struct ln_n58_recovery_pins {
    uint8_t blocks[4][1024]; /* up to8192 physical erase blocks per CE */
    uint8_t installation_id[32],mount_nonce[32],map_sha256[32],recovery_sha256[32];
    uint32_t banks,physical_blocks,protected_blocks;
    bool complete;
};
/* ZERO once after hardware reset. Build only from a fully admitted table bound
 * to a fresh exact R readback and owned nonce. The bytes are syntax/hash-checked
 * again; this API cannot prove physical ownership, all-owner registration or
 * that OPEN was published. A completed set cannot be replaced/cleared here.
 * Unpinning needs all3 CLOSED+idle AFTER WAL dissolution and fresh legacy FAT
 * exact-R proof; no release API is provided until that owner is implemented.
 * Buffers remain exclusively owned; rejection leaves the output unchanged. */
bool ln_n58_recovery_pins_build(struct ln_n58_recovery_pins *pins,
    const struct ln_n58_recovery_policy *policy,const struct ln_n58_recovery_reference *reference,
    const uint8_t *table,unsigned bytes);
/* true means DENY touching any page in this erase block. Unknown, incomplete,
 * invalid state or out-of-bounds requests conservatively deny every operation.
 * false is ONLY absence from this R deny set, never native write authority. */
bool ln_n58_recovery_pins_protected(const struct ln_n58_recovery_pins *pins,
    unsigned ce,uint32_t physical_row);
#endif
