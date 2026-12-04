#ifndef LINNET_N58_BOARD_H
#define LINNET_N58_BOARD_H
#include <stdbool.h>
#include <stdint.h>
struct ln_n58_board_state {
    uint32_t error;
    uint8_t light_owned,hold_valid,hold_locked,hold_before,hold_after;
    uint8_t saved_led[2],current_led[2];
};
/* D1759 STATUSB input 2 bit 0: require two agreeing, restored transactions.
 * No Classic PMU register, headphone bit, charging or rail policy is implied. */
bool ln_n58_board_hold(bool *locked);
/* N58 jack-detect GPIO5.0, high when inserted. Passive agreeing samples only;
 * preserve GPIO mux/direction and the caller's value on an unstable read. */
bool ln_n58_board_headphones(bool *inserted);
/* The player uses levels 64..128. Retain the two original registers for restore. */
bool ln_n58_board_backlight(bool on,uint8_t level);
bool ln_n58_board_light_open(void);
/* OS on/off is distinct from restoring a previous owner's saved baseline.
 * Off writes LEDCTL=0 and verifies it. On uses the qualified fixed tuple. */
bool ln_n58_board_light_set(bool on);
bool ln_n58_board_light_restore(void);
bool ln_n58_board_light_active(void);
void ln_n58_board_snapshot(struct ln_n58_board_state *out);
#endif
