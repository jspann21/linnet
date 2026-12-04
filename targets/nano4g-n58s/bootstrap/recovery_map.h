#ifndef LINNET_N58_RECOVERY_MAP_H
#define LINNET_N58_RECOVERY_MAP_H
#include <stdbool.h>
#include <stdint.h>
#define LN_N58_RECOVERY_MAP_HEADER 128u
#define LN_N58_RECOVERY_MAP_ENTRIES 1024u
#define LN_N58_RECOVERY_MAP_MAX (132u+12u*LN_N58_RECOVERY_MAP_ENTRIES)
#define LN_N58_RECOVERY_FRAGMENT_DATA 1404u
struct ln_n58_recovery_policy {
    uint32_t banks,blocks,image_bytes,wal_abi;
    uint8_t installation_id[32],mount_nonce[32],image_sha256[32];
};
struct ln_n58_recovery_slice {
    uint32_t row;
    uint16_t offset,bytes;
    uint8_t ce,reserved[3];
};
struct ln_n58_recovery_reference {
    uint32_t bytes,fragments;
    uint8_t sha256[32];
};
/* Private recovery-table codec, not an installed feature or read/write lease.
 * policy MUST independently bind the executing installation's immutable R,
 * current OPEN nonce/WAL ABI and fresh physical geometry. Root4 must bind the
 * complete reference in its semantic identity; v3 supplies no such reference.
 * Slices are ordered source bytes in decoded4096-byte media pages. Destination
 * is the checked running cursor [0,image_bytes); CE/row/source offset/count are
 * explicit. Boot block0 is always excluded. Other factory/VFL/firmware/media
 * ownership, full-image/header validation, physical provenance and all-owner
 * whole-erase-block pins are separate mandatory prerequisites. No I/O occurs.
 * Buffers remain exclusively owned; no alias/wrap/partial output on rejection. */
unsigned ln_n58_recovery_map_bytes(unsigned entries);
/* Syntax/bounds only; these never establish physical/installation admission. */
bool ln_n58_recovery_policy_valid(const struct ln_n58_recovery_policy *policy);
bool ln_n58_recovery_reference_valid(const struct ln_n58_recovery_reference *reference);
bool ln_n58_recovery_map_encode(const struct ln_n58_recovery_policy *policy,
    const struct ln_n58_recovery_slice *slices,unsigned entries,uint8_t *out,unsigned bytes);
bool ln_n58_recovery_map_validate(const struct ln_n58_recovery_policy *policy,
    const uint8_t *data,unsigned bytes,const uint8_t expected_sha256[32]);
/* Bounds-only extraction from an exclusively owned table already admitted by
 * validate(). This function does NOT establish hash/identity/ownership or pins. */
bool ln_n58_recovery_map_slice(const uint8_t *data,unsigned bytes,unsigned index,
    struct ln_n58_recovery_slice *out);
/* Each1536-byte frame is later protected by boot_page's physical Boot-BCH.
 * Every independent replica must assemble the SAME complete validated table.
 * Orphan tables do not select roots or authorize startup. Fragment/member
 * ordinals, table hash/length, nonce, padding and CRC are canonical. */
bool ln_n58_recovery_frame_encode(const struct ln_n58_recovery_policy *policy,
    const uint8_t *table,unsigned bytes,unsigned member,unsigned index,uint8_t out[1536]);
bool ln_n58_recovery_frame_decode(const struct ln_n58_recovery_policy *policy,
    const struct ln_n58_recovery_reference *reference,const uint8_t frame[1536],
    unsigned member,unsigned index,uint8_t *out,unsigned capacity,unsigned *copied);
#endif
