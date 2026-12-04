#ifndef LINNET_N58_RTC_CALENDAR_H
#define LINNET_N58_RTC_CALENDAR_H
#include "hal/api/power.h"
/* The foreground state machine performs at most one bounded I2C operation
 * per step. The caller schedules each step against the calendar deadline. */
void ln_n58_rtc_calendar_init(void);
enum ln_calendar_result ln_n58_rtc_calendar_begin(const struct ln_calendar *value,uint32_t now);
enum ln_calendar_result ln_n58_rtc_calendar_step(uint32_t now);
/* busy is a foreground operation, blocks_reads is persistent exclusion.
 * A terminal UNKNOWN is not busy, but may still block every PMU/I2C user. */
bool ln_n58_rtc_calendar_busy(void);
bool ln_n58_rtc_calendar_blocks_reads(void);
/* UINT32_MAX when idle. An idle-but-blocked HAL must not reuse stale RTC
 * sampler deadlines; schedule its ordinary executive wake separately. */
uint32_t ln_n58_rtc_calendar_deadline(void);
bool ln_n58_rtc_calendar_close(void);
/* Existing B8 indices0/1, exactly14 words and unchanged field positions. */
void ln_n58_rtc_calendar_diagnostics(uint32_t out[14]);
void ln_n58_rtc_calendar_detail(uint32_t out[14]);
/* New cached-only packets, suggested B8 indices2/3. Neither performs I2C. */
void ln_n58_rtc_calendar_protocol(uint32_t out[14]);
void ln_n58_rtc_calendar_timing(uint32_t out[14]);
void ln_n58_rtc_calendar_observation(uint32_t out[14]);
#endif
