#ifndef LINNET_N58_BOOT_SETTINGS_H
#define LINNET_N58_BOOT_SETTINGS_H
#include <stdbool.h>
#include <stdint.h>
/* Development-only bounded settings backend. Uses existing STAT512 records in
 * Boot-BCH frames; no media-sector write, erase or ordinary installer grant.
 * Native admission/readback must succeed in this RAM lifetime before arming. */
void ln_n58_boot_settings_poll(void);
void ln_n58_boot_settings_status(uint32_t out[14]);
bool ln_n58_boot_settings_available(void);
bool ln_n58_boot_settings_arm(void);
bool ln_n58_boot_settings_interrupt(void);
int ln_n58_boot_settings(bool write,uint8_t *data,uint32_t *length);
#endif
