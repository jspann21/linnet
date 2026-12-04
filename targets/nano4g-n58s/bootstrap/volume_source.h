#ifndef LINNET_N58_VOLUME_SOURCE_H
#define LINNET_N58_VOLUME_SOURCE_H
#include <stdint.h>
#include <stdbool.h>
/* Read consecutive internal 512-byte sectors within one verified NAND page.
 * Returns 1 on success. Failure leaves the destination untouched. */
uint32_t ln_n58_volume_read_page_slice(uint32_t sector,unsigned count,uint8_t *out);
uint32_t ln_n58_volume_read512(uint32_t sector,uint8_t out[512]);
/* Read provenance in the mapper's INTERNAL512-byte sector space. It is not a
 * public media-relative LBA, BPB sector or Windows exported block. Source is
 * the exact decoded physical cache fill, not a later independent map lookup.
 * No writes, pins, recovery map publication or ownership admission is implied. */
struct ln_n58_volume_source {
    uint32_t epoch,lpn,sequence,row;
    uint16_t offset,bytes;
    uint8_t ce,reserved[3];
};
/* Nonzero only while this read-only mapper is READY. Every begin attempt
 * advances the RAM lifetime; abort/failure invalidates availability. */
uint32_t ln_n58_volume_source_epoch(void);
/* A frozen exclusive mapper session is mandatory. Complete verified512-byte
 * read/cache copy plus its exact physical provenance. Caller must independently
 * prove a requested file extent lies within the dynamically discovered media
 * view. Expected epoch cannot be guessed from a unit identity or saved receipt.
 * Source output remains unchanged on failure; the data buffer may be partial.
 * Caller owns disjoint data/source buffers; neither may alias mapper scratch. */
uint32_t ln_n58_volume_read512_source(uint32_t internal_sector,uint32_t expected_epoch,
    uint8_t data[512],struct ln_n58_volume_source *source);
/* Recovery preparation only: independently read a captured physical media
 * page twice through the still-frozen legacy mapper's existing DMA scratch.
 * Caller first admits Root/descriptor/full READID and original evidence,
 * validates the whole serialized R map and retains its deny pins. This helper
 * supplies no map, allocation, writer or boot permission. Boot block0 is
 * excluded. Failure never publishes partial bytes as a valid R image. */
bool ln_n58_volume_capture_read(uint32_t expected_epoch,unsigned ce,uint32_t row,uint8_t raw[4352]);
/* Root-absent read-only preparation: one physical acquisition through the
 * frozen mapper's existing DMA reservation, then copy to caller-owned CPU
 * memory. The caller admits the complete provisional R map before selecting
 * a slice and independently compares two acquisitions. No publication ledger,
 * pins, erase lease or write authority is created. */
uint32_t ln_n58_volume_proposal_read(uint32_t expected_epoch,unsigned ce,uint32_t row,uint8_t raw[4352]);
struct ln_n58_recovery_root_scan;
struct ln_n58_recovery_installation;
struct ln_n58_recovery_capture;
struct ln_n58_recovery_reference;
struct ln_n58_recovery_pins;
/* Private native readback ledger for subsequent namespace publication. Rebuild
 * INIT from live original evidence, compare actual captured slice provenance,
 * refresh full READID, then hash the physical double reads in map order. No
 * caller supplies a completion attestation; no flash permission is granted. */
bool ln_n58_volume_capture_begin(uint32_t expected_epoch,const void *owner,
    const struct ln_n58_recovery_root_scan *head,const struct ln_n58_recovery_installation *installation,
    const struct ln_n58_recovery_capture *capture,const struct ln_n58_recovery_reference *reference,
    const uint8_t *map,unsigned bytes,const struct ln_n58_recovery_pins *pins,const uint8_t init[4096]);
bool ln_n58_volume_capture_complete(uint32_t expected_epoch,const void *owner);
/* Retire only an idle, fully verified read-only capture before a new native
 * CLOSED maintenance lifetime. Namespace publication must not have started. */
bool ln_n58_volume_capture_release(uint32_t expected_epoch,const void *owner);
/* Native captured-R owner only; all addresses/frames and INIT are reconstructed
 * privately. Full fresh Boot inventory -> all3 MAP -> fresh inventory -> all3
 * INIT -> fresh inventory -> all3 OPEN -> final full inventory and idle. Append
 * only; no erase, primary mutation, DATA admission or USB caller. Every failure
 * consumes this session's authority; uncertainty retains quarantine. */
bool ln_n58_volume_namespace_begin(uint32_t expected_epoch,const void *owner);
bool ln_n58_volume_namespace_poll(uint32_t expected_epoch,const void *owner);
bool ln_n58_volume_namespace_complete(uint32_t expected_epoch,const void *owner,uint32_t *scan_epoch);
bool ln_n58_volume_namespace_space_shortage(uint32_t expected_epoch,const void *owner);
bool ln_n58_volume_namespace_release_for_gc(uint32_t expected_epoch,const void *owner,uint32_t *scan_epoch);
/* Retained CPU state only; no reads, publication or restart authority. */
void ln_n58_volume_namespace_status(uint32_t out[14]);
#endif
