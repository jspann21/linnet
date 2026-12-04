#ifndef LINNET_N58_RECOVERY_ROOT_H
#define LINNET_N58_RECOVERY_ROOT_H
#include "journal_root.h"
#include "recovery_map.h"
#define LN_N58_RECOVERY_NATIVE_CLOSED 1u
#define LN_N58_RECOVERY_NATIVE_INITIAL 2u
#define LN_N58_RECOVERY_NATIVE_ACTIVE 3u
#define LN_N58_RECOVERY_NATIVE_DRAIN 4u
/* Private v4 codec, alongside (not a replacement reader for) unpublished v3.
 * No Root4 namespace, immutable recovery R, installation-v2 binding, native
 * read/write backend or migration has been admitted. The v3 publisher/region
 * inventory MUST NOT be fed projected v4 state: they do not implement map
 * replication, pin/close barriers or variable checkpoint-prefix admission.
 * R/build/full-image SHA, WAL ABI and pin policy are immutable membership.
 * The map reference is present iff OPEN and is included in semantic identity.
 * CLOSED requires a previously proved legacy-compatible checkpoint AND exact R
 * reachable through fresh legacy FAT BEFORE its first physical root copy. */
struct ln_n58_recovery_root {
    struct ln_n58_journal_root state;
    uint32_t map_schema,wal_abi,pin_policy,recovery_bytes;
    struct ln_n58_recovery_reference map;
    uint8_t recovery_build[32],recovery_sha256[32];
    /* Zero/zero is the older read-only candidate. OWN1 persists the actual
     * ownership phase and independently discovered Windows logical block
     * size. INITIAL cannot acknowledge data/Boot mutation; ACTIVE with a
     * missing lease quorum is recovery-only, never original-state replay. */
    uint32_t native_ownership,usb_logical_bytes;
};
/* Caller supplies an exclusively owned disjoint4096-byte projection workspace.
 * Projection reuses v3 base-field/Boot validation internally; it is NOT another
 * authoritative root or a fallback candidate. Both formats reject the other.
 * out remains unchanged on every rejection; scratch may change. */
bool ln_n58_recovery_root_encode(const struct ln_n58_recovery_root *root,
    uint8_t out[4096],uint8_t scratch[4096]);
bool ln_n58_recovery_root_decode(const uint8_t data[4096],
    struct ln_n58_recovery_root *root,uint8_t scratch[4096]);
bool ln_n58_recovery_root_same_membership(const struct ln_n58_recovery_root *a,
    const struct ln_n58_recovery_root *b);
/* Complete4096-byte canonical Root4 identity in one1536-byte Boot-BCH frame.
 * The same external projection workspace is retained until this call returns. */
bool ln_n58_recovery_root_frame_encode(const uint8_t root[4096],unsigned member,
    uint8_t frame[1536],uint8_t scratch[4096]);
bool ln_n58_recovery_root_frame_decode(const uint8_t frame[1536],unsigned member,
    uint8_t root[4096],uint8_t scratch[4096]);
/* Read-only selection can decode directly to CPU fields with one4096-byte
 * workspace, without retaining a second canonical payload. No output is
 * changed on failure; the caller still needs an independently admitted member. */
bool ln_n58_recovery_root_frame_record(const uint8_t frame[1536],unsigned member,
    struct ln_n58_recovery_root *root,uint8_t scratch[4096]);
#endif
