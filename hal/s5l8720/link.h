#ifndef LINNET_N58_LINK_H
#define LINNET_N58_LINK_H
#include <stdbool.h>
#include <stdint.h>
/* Standard Linnet Link frames carried by the installed Apple control driver.
 * The USB owner retires transmitted bytes only after the control status stage. */
void ln_n58_link_init(void);
void ln_n58_link_reset(void);
bool ln_n58_link_receive(const uint8_t *bytes,uint32_t size);
uint32_t ln_n58_link_read(uint8_t *bytes,uint32_t capacity);
void ln_n58_link_retire(uint32_t size);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Volatile normal-OS upload only; neither entry nor NAND admission. */
bool ln_n58_bulk_upload_live(void);
bool ln_n58_bulk_upload_begin(const uint8_t request[256]);
bool ln_n58_bulk_upload_chunk(const uint8_t packet[65536],uint32_t crc);
bool ln_n58_bulk_upload_status(uint8_t out[256]);
#endif
#endif
