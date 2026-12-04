#ifndef LINNET_N58_JOURNAL_ROOT_H
#define LINNET_N58_JOURNAL_ROOT_H
#include <stdbool.h>
#include "boot/include/linnet_boot.h"
#define LN_N58_JOURNAL_ROOT_BYTES 4096u
#define LN_N58_JOURNAL_ROOT_HEADER 1024u
#define LN_N58_JOURNAL_ROOT_OPEN 1u
#define LN_N58_JOURNAL_ROOT_STABLE 0u
#define LN_N58_JOURNAL_ROOT_INTENT 1u
#define LN_N58_JOURNAL_ROOT_NO_MEMBER UINT32_MAX
/* Private v3 candidate, not an installed feature or write lease. Three full
 * roots occupy independently admitted non-primary boot erase units. Each has
 * the SAME authenticated Apple image prefix. Ordinary root GC must never erase
 * the native primary. Existing whole-block padding is programmed, so converting
 * it requires separately admitted complete-block maintenance, never append.
 * Discovery, ownership, image authentication, full physical readback, recovery
 * capacity and native boot integration are separate mandatory prerequisites. */
struct ln_n58_journal_root {
    uint64_t generation,mount_generation;
    uint32_t flags;
    uint32_t physical_blocks,physical_bytes,usable,media_first_page,media_pages;
    uint32_t control_usn,data_sequence;
    uint32_t primary_bank,apple_bank,anchor_bank[3];
    uint16_t controls[3];
    uint8_t parity[4],chip_id[4][12];
    struct ln_boot_state boot;
    uint32_t slot_bytes[2];
    uint8_t slot_build[2][32],slot_sha256[2][32];
    uint8_t apple_sha256[32],bootstrap_sha256[32],previous_sha256[32],mount_nonce[32];
    uint8_t context_sha256[32],vfl_sha256[4][32],factory_sha256[4][32];
    uint32_t apple_bytes,bootstrap_bytes,membership_generation;
    uint32_t phase,victim,erase_incarnation;
    uint8_t operation_id[32],installation_id[32],semantic_id[32];
};
/* Full payload is canonical, including erased padding. Invalid arguments or
 * overlapping buffers never publish a partially encoded record. Decoding an
 * invalid ordinary record clears the output; unsafe pointer arguments do not. */
bool ln_n58_journal_root_encode(const struct ln_n58_journal_root *root,uint8_t out[4096]);
bool ln_n58_journal_root_decode(const uint8_t data[4096],struct ln_n58_journal_root *root);
/* Ordinary publication cannot migrate installation, image prefix, geometry or
 * member identity. A membership change needs a separate migration protocol. */
bool ln_n58_journal_root_same_membership(const struct ln_n58_journal_root *a,
    const struct ln_n58_journal_root *b);
#endif
