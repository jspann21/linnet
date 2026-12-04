#ifndef LINNET_N58_BCH_H
#define LINNET_N58_BCH_H
#include <stdint.h>
#include <stdbool.h>
bool ln_n58_bch_exact(const uint8_t *data,const uint8_t *metadata,unsigned metadata_bytes,
                      const uint8_t *parity,unsigned parity_bytes);
/* Original media/metadata encoder, distinct from BootROM's three-chunk page
 * framing. Invalid parameters fail before touching the parity output. */
bool ln_n58_bch_encode(const uint8_t data[512],const uint8_t *metadata,unsigned metadata_bytes,
                       uint8_t *parity,unsigned parity_bytes);
void ln_n58_boot_ecc(const uint8_t data[512],uint8_t parity[26]);
#ifdef LINNET_N58_BCH_FAST
/* Correct RAM copies only. -1 means uncorrectable; 0..t is a verified bit
 * count. The caller retains the original physical CRC before correction. */
int ln_n58_bch_correct(uint8_t *data,uint8_t *metadata,unsigned metadata_bytes,
                       uint8_t *parity,unsigned parity_bytes);
#endif
#endif
