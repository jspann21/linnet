#ifndef LINNET_N58_RTC_H
#define LINNET_N58_RTC_H
#include "hal/api/power.h"
/* D1759 retained binary calendar. Reads never access read-clear PMU events.
 * One bounded I2C transaction per poll; no clock or alarm writes. */
void ln_n58_rtc_init(uint32_t now);
void ln_n58_rtc_invalidate(uint32_t now);
bool ln_n58_rtc_poll(uint32_t now);
uint32_t ln_n58_rtc_deadline(void);
enum ln_calendar_read_result ln_n58_rtc_snapshot(uint32_t now,struct ln_calendar *out);
bool ln_n58_rtc_decode(const uint8_t raw[6],struct ln_calendar *out);
void ln_n58_rtc_diagnostics(uint32_t out[14]);
#endif
