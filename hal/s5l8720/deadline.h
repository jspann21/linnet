#ifndef LINNET_S5L8720_DEADLINE_H
#define LINNET_S5L8720_DEADLINE_H
#include <stdbool.h>
#include <stdint.h>
#define LN_S5L8720_DEADLINE_IRQ 7u
struct ln_s5l8720_deadline_status {
    uint32_t owned,armed,error,requested_us,started_us,events,last_elapsed_us;
    uint32_t control,command,prescale,compare,count,pending;
};
/* Timer F, separate from the qualified Timer E clock. Init admits only a
 * fully gated, stopped, zero-count resource without pending F events. It
 * preserves original configuration/gates and never owns another timer. */
bool ln_s5l8720_deadline_init(void);
bool ln_s5l8720_deadline_arm(uint32_t microseconds);
bool ln_s5l8720_deadline_pending(void);
bool ln_s5l8720_deadline_take(void);
bool ln_s5l8720_deadline_stop(void);
bool ln_s5l8720_deadline_close(void);
bool ln_s5l8720_deadline_active(void);
void ln_s5l8720_deadline_snapshot(struct ln_s5l8720_deadline_status *out);
#endif
