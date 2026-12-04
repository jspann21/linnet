#ifndef LINNET_S5L8720_WATCHDOG_H
#define LINNET_S5L8720_WATCHDOG_H
#include <stdbool.h>
#include <stdint.h>
#define LN_S5L8720_WATCHDOG_IRQ 8u
struct ln_s5l8720_watchdog_status {
    uint32_t owned,armed,error,period_us,started_us,events,last_elapsed_us;
    uint32_t prior_counter,control,command,count;
};
/* Timer A, measured 50 kHz at CON40/PRE239. Requires its two gates off and
 * controller stopped. Ownership discards the inactive counter; close restores
 * configuration/gates and leaves the counter zero. Does not route/enable VIC
 * interrupts or change CPU masks persistently. The executive owns FIQ policy. */
bool ln_s5l8720_watchdog_init(void);
bool ln_s5l8720_watchdog_arm(uint32_t milliseconds);
bool ln_s5l8720_watchdog_feed(void);
bool ln_s5l8720_watchdog_pending(void);
bool ln_s5l8720_watchdog_take(void);
bool ln_s5l8720_watchdog_stop(void);
bool ln_s5l8720_watchdog_close(void);
bool ln_s5l8720_watchdog_active(void);
void ln_s5l8720_watchdog_snapshot(struct ln_s5l8720_watchdog_status *out);
#endif
