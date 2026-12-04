#pragma once
#include <stdint.h>
#include <stdbool.h>
void ln_n58_disk_mode(const char *serial,uint32_t sector_bytes,bool writable);
enum ln_n58_disk_return_stage {
    LN_N58_DISK_CLOSED = 32, LN_N58_DISK_DMA, LN_N58_DISK_IDENTITY,
    LN_N58_DISK_QUEUE, LN_N58_DISK_DEFAULTS, LN_N58_DISK_PANEL,
    LN_N58_DISK_LINK, LN_N58_DISK_SHELL, LN_N58_DISK_TIMER
};
bool ln_n58_disk_resume_timer(uint32_t player_flags);
_Noreturn void ln_n58_disk_return_failed(enum ln_n58_disk_return_stage stage);
