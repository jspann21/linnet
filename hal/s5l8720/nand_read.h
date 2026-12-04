#ifndef LINNET_S5L8720_NAND_READ_H
#define LINNET_S5L8720_NAND_READ_H
#include <stdbool.h>
#include <stdint.h>
enum ln_n58_reader_phase {LN_N58_READER_OFF,LN_N58_READER_MAPPING,LN_N58_READER_READY,
                         LN_N58_READER_READING,LN_N58_READER_FAILED};
enum ln_n58_reader_error {LN_N58_READ_OK,LN_N58_READ_TIMEOUT,LN_N58_READ_MAPPING,
                         LN_N58_READ_MEDIA,LN_N58_READ_ENVIRONMENT,LN_N58_READ_CANCELED,
                         LN_N58_READ_GEOMETRY};
struct ln_n58_reader_status {
    uint32_t phase,error,epoch,sectors,completed,hardware_status;
    uint32_t volume_phase,volume_error,chip_count,corrected_bits;
    uint32_t mapped_sectors,media_start;
};
/* Read-only native adapter around Linnet's VSVFL/Whimory mapper. The executive
 * supplies its wrapping microsecond clock. Init processes one mapping page per
 * poll. Reads copy the requested sectors from at most one verified NAND page
 * per poll, preserving explicit errors and sector-level completion counts.
 * Caller owns its destination until take() retires the accepted request.
 * This component cannot flush, program, erase or satisfy durable OS state. */
/* Public LBAs start at Apple's unique internal media partition, not the
 * mapper's whole address space. Both boundaries come from the live NAND MBR;
 * its entries use 4096-byte internal pages. System partitions stay excluded. */
bool ln_n58_reader_init(uint32_t now,uint32_t timeout_us);
void ln_n58_reader_poll(uint32_t now);
bool ln_n58_reader_start(uint64_t sector,uint32_t count,uint8_t *destination,
                         uint32_t now,uint32_t timeout_us);
/* Foreground boundary only. Mapping aborts to OFF with a fresh epoch and no
 * data completion. Active reads retain their CANCELED result until take(). */
void ln_n58_reader_cancel(void);
bool ln_n58_reader_take(uint32_t *status,uint32_t *completed);
void ln_n58_reader_snapshot(struct ln_n58_reader_status *out);
#endif
