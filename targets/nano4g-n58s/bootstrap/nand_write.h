#ifndef LINNET_N58_NAND_WRITE_H
#define LINNET_N58_NAND_WRITE_H
#include <stdint.h>
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Only the serialized MSC ATA owner brackets a run. Zero drops the proof.
 * Each HEAD still probes all four chips before publication. */
void ln_n58_nand_write_run(unsigned pages);
/* Error-only CPU evidence. Begin invalidates the previous serialized callback,
 * including callbacks refused before the physical writer is reached. No NAND
 * read, admission, retry or change to the writer result is supplied. */
struct ln_n58_nand_write_fault {
    const uint8_t *source;
    uint32_t ce,row,bytes,stage,pass,difference;
    uint8_t expected_sha256[32],source_sha256[32],raw_sha256[32],metadata[10];
    uint32_t first_pass,first_difference,sample_mask;
    uint8_t first_raw_sha256[32];
    uint32_t program_completion_status;
};
void ln_n58_nand_write_fault_begin(unsigned ce,uint32_t row,const uint8_t *source,unsigned bytes);
int ln_n58_nand_write_fault_snapshot(unsigned ce,uint32_t row,const uint8_t *source,unsigned bytes,
                                    struct ln_n58_nand_write_fault *out);
#endif

/* Experimental physical controller backend, not an ownership/admission API.
 * The native caller must freeze every NAND user, retain its exact source/work
 * buffers and prove allocation, pins, epoch and recovery before either call.
 * No ordinary build or USB command connects this backend. Current profile
 * selection is limited to the separately admitted bring-up chip families.
 * Primary boot block zero is always protected. Geometry/READID are rechecked.
 *
 * tx needs512 readable/writable bytes, rx4352; both32-byte aligned and in the
 * currently admitted DMA region. They and encoded must be disjoint. Encoded
 * contains exactly physical_bytes; the final partial DMA chunk is CPU-padded.
 * Program requires two complete FF reads before its single80/data/10 sequence.
 * Readback is complete and independent. Erase likewise verifies every page.
 *
 * 1 means known-idle, verified completion. 64/66 refuse before mutation;
 * 81/83/85 report known-idle NAND/blank/readback failure. An attempted page
 * stays consumed even on failure or an FF result: only the native owner may
 * establish a new lease/reclamation decision. Uncertain command/DMA resets
 * instead of returning reusable memory. These primitives supply no FTL flush,
 * durable acknowledgement, allocator, retirement or general write grant. */
uint32_t ln_n58_nand_write_page(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned physical_bytes,uint8_t tx[512],uint8_t rx[4352]);
/* Fixed native commissioning owner only, currently unbound. expected_sha256
 * must come from that owner's previously sealed exact frame/source-page proof,
 * not a digest computed from a possibly changed buffer at submission. Refuse
 * a changed source before loading; hash the actual DMA chunks and recheck the
 * source before program-confirm. A changed upload resets without confirming.
 * Same geometry, ownership, erased-page and independent readback requirements
 * as the strict primitive above; the digest supplies no write permission. */
uint32_t ln_n58_nand_write_page_fenced(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned physical_bytes,uint8_t tx[512],uint8_t rx[4352],const uint8_t expected_sha256[32]);
/* DATA-only variant. Native callers separately prove DATA role and parity.
 * With LINNET_N58_BCH_FAST, one corrected bit across the WHOLE page is accepted only when every corrected
 * physical byte equals the SHA-fenced encoded source, including meta/parity and
 * unused spare. Both independent reads must pass. Metadata/boot callers retain
 * the strict primitive above. Non-BCH profiles remain pristine-only.
 * No second program, retry or allocation is added. */
uint32_t ln_n58_nand_write_page_data(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned physical_bytes,unsigned parity,uint8_t tx[512],uint8_t rx[4352]);
uint32_t ln_n58_nand_erase_owned_block(unsigned ce,uint32_t block,unsigned physical_bytes,
    uint8_t rx[4352]);
#endif
