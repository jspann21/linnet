#ifndef LINNET_N58_BOOT_PAGE_H
#define LINNET_N58_BOOT_PAGE_H
#include <stdbool.h>
#include <stdint.h>
/* Three512-byte Boot-BCH codewords, each preceded by26 parity bytes. Exact
 * physical geometry is independently discovered; this is not media framing.
 * No NAND I/O, bad-block allocation or program/erase authority is supplied. */
bool ln_n58_boot_page_encode(const uint8_t logical[1536],uint8_t *raw,unsigned physical_bytes);
/* Correct a RAM copy only. Return total corrected bits or-1. Complete physical
 * FF is not a valid codeword and must be classified separately before decode.
 * A failed correction may change raw RAM; logical output changes only after
 * every codeword AND all unprotected physical padding validate. */
int ln_n58_boot_page_decode(uint8_t *raw,unsigned physical_bytes,bool correct,uint8_t logical[1536]);
#endif
