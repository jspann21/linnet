#ifndef LINNET_N58_MEDIA_PAGE_H
#define LINNET_N58_MEDIA_PAGE_H
#include <stdbool.h>
#include <stdint.h>
/* Physical media format only: ten metadata bytes and eight BCH codewords.
 * Geometry/parity must come from live admission. These routines perform no
 * NAND I/O and confer no allocation, program, or erase authority. The physical
 * size is exactly 4096+128 or 4096+218, never a captured 4352-byte window. */
bool ln_n58_media_page_encode(const uint8_t data[4096],const uint8_t metadata[10],
                              unsigned parity_bytes,uint8_t *raw,unsigned physical_bytes);
/* Correction changes raw RAM in place. Return total corrected bits or -1.
 * Output data is published only after all eight codewords validate. Source
 * and destination must be disjoint. A failed correction may alter raw RAM. */
int ln_n58_media_page_decode(uint8_t *raw,unsigned physical_bytes,unsigned parity_bytes,
                             bool correct,uint8_t data[4096]);
#endif
