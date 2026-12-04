#ifndef LINNET_N58_DISPLAY_STATUS_H
#define LINNET_N58_DISPLAY_STATUS_H
#include <stdbool.h>
#include <stdint.h>
void ln_n58_display_standby(bool enabled);
bool ln_n58_display_ready(bool visible);
/* Read-only foreground progress, independent of the panel's physical quality. */
void ln_n58_display_diagnostics(uint32_t words[14]);
/* Read-only cumulative timing and foreground paint accounting. */
void ln_n58_display_timing(uint32_t words[14]);
void ln_n58_display_paint_time(uint32_t elapsed);
#endif
