#pragma once
#include <stdbool.h>
#include <stdint.h>
_Noreturn void ln_s5l_disk_mode(const char *serial,uint32_t sector_bytes,bool writable);
#if defined(LINNET_IMAGE_OS) && !defined(LINNET_SRAM_MONITOR)
enum { LN_S5L_DISK_READ_BYTES=48u*1024u };
uint8_t *ln_s5l_ata_disk_read_buffer(uint64_t lba,uint32_t sectors,uint8_t *fallback);
bool ln_s5l_ata_disk_read_owned(const uint8_t *buffer);
#endif
