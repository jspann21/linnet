#ifndef LINNET_N58_BATTERY_H
#define LINNET_N58_BATTERY_H
#include <stdbool.h>
#include <stdint.h>
/* Owned D1759 VBAT conversion. Raw/mV only; no battery-percent calibration or
 * charger authority is implied. Every conversion restores its fresh baseline. */
void ln_n58_battery_init(uint32_t now);
bool ln_n58_battery_poll(uint32_t now);
bool ln_n58_battery_pending(void);
/* BASE between conversions has no ADC ownership and can be paused by an
 * explicit foreground calendar transaction. Pending also includes that wait. */
bool ln_n58_battery_busy(void);
uint32_t ln_n58_battery_deadline(void);
bool ln_n58_battery_close(void);
void ln_n58_battery_diagnostics(uint32_t out[14]);
bool ln_n58_battery_reading(uint32_t now,uint16_t *raw,uint16_t *mv,uint32_t *sample_time);
#endif
