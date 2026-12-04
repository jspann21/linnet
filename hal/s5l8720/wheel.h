#ifndef LINNET_S5L8720_WHEEL_H
#define LINNET_S5L8720_WHEEL_H
#include <stdbool.h>
#include <stdint.h>
enum ln_s5l8720_wheel_phase {LN_S5L8720_WHEEL_OFF,LN_S5L8720_WHEEL_WAIT,
    LN_S5L8720_WHEEL_READY,LN_S5L8720_WHEEL_FAILED};
struct ln_s5l8720_wheel_status {
    uint32_t phase,error,owned,packets,invalid_packets,handshakes;
    uint32_t last_packet,last_events,last_status,timestamp_us,buttons;
    uint8_t touched,position;
};
/* Foreground, polled ownership of the stopped controller. Does not enable
 * IRQ23, configure PMU rails, infer Hold/headphones or generate UI events.
 * Init starts a bounded handshake; poll consumes at most one pending word.
 * Close verifies controller/pin/gate restoration before releasing ownership. */
bool ln_s5l8720_wheel_init(void);
bool ln_s5l8720_wheel_poll(void);
bool ln_s5l8720_wheel_close(void);
bool ln_s5l8720_wheel_active(void);
void ln_s5l8720_wheel_snapshot(struct ln_s5l8720_wheel_status *out);
#endif
