#ifndef LINNET_S5L8720_TIMER_H
#define LINNET_S5L8720_TIMER_H
#include <stdbool.h>
#include <stdint.h>
/* Timer E is the native executive's free-running microsecond source, with a
 * boot-local wrapping epoch that is retained by repeated init calls. This
 * does not initialize MIU or provide an SDRAM-retention dependency. */
bool ln_s5l8720_time_init(void);
uint32_t ln_s5l8720_time_us(void);
bool ln_s5l8720_delay_us(uint32_t microseconds);
void ln_s5l8720_time_snapshot(uint8_t out[64]);
#endif
