#ifndef LINNET_S5L8720_CLOCK_OBSERVATION_H
#define LINNET_S5L8720_CLOCK_OBSERVATION_H
#include <stdbool.h>
#include <stdint.h>
/* Read-only clock/configuration evidence. No gate, PLL, divider, GPIO or I2S
 * writes. This neither derives an unverified frequency nor selects a codec. */
bool ln_n58_clock_observation(unsigned selector,uint32_t out[14]);
#endif
