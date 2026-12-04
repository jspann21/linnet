#ifndef LINNET_S5L8720_CLOCK_POLICY_H
#define LINNET_S5L8720_CLOCK_POLICY_H
#include <stdbool.h>
#include <stdint.h>
/* Conservative fixed-profile policy. Capture only during admitted physical
 * startup; a repeated init cannot adopt a changed profile. No clock writes. */
bool ln_n58_clock_policy_init(void);
/* Request zero means preserve the exact admitted profile. Numerical
 * transitions remain unsupported, including a nominally equivalent rate. */
bool ln_n58_clock_preserve(uint32_t requested_hz);
uint32_t ln_n58_clock_policy_error(void);
void ln_n58_clock_policy_diagnostics(uint32_t out[14]);
#endif
