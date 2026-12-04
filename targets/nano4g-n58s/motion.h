#ifndef LINNET_N58_MOTION_H
#define LINNET_N58_MOTION_H
#include <stdbool.h>
#include <stdint.h>
enum ln_n58_accel_phase {LN_N58_ACCEL_OFF,LN_N58_ACCEL_WAIT,LN_N58_ACCEL_X,
    LN_N58_ACCEL_Y,LN_N58_ACCEL_Z,LN_N58_ACCEL_CHECK,LN_N58_ACCEL_FAILED};
struct ln_n58_accel_state {
    uint32_t phase,error,samples,discarded,timestamp_us,span_us,next_deadline,service_stalls;
    int8_t xyz[3];
    uint8_t address,saved_control,status_before,status_after,valid;
};
/* Raw sensor axes only: no mounting transform, calibration or UI orientation
 * is inferred. Poll performs at most one I2C transaction. Close restores and
 * reads back CTRL1; failed restoration retains ownership for another close. */
bool ln_n58_accel_init(void);
bool ln_n58_accel_poll(uint32_t now);
bool ln_n58_accel_close(void);
bool ln_n58_accel_active(void);
void ln_n58_accel_snapshot(struct ln_n58_accel_state *out);
/* Foreground observation only: no I2C or configuration changes. */
void ln_n58_accel_diagnostics(uint32_t out[14]);
#endif
