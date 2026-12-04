#ifndef LINNET_N58_PMU_H
#define LINNET_N58_PMU_H
#include <stdbool.h>
#include <stdint.h>
/* Finite read-only discovery. No event, rail, reset, charge or ADC writes. */
void ln_n58_pmu_init(uint32_t now);
bool ln_n58_pmu_discover(uint32_t now);
bool ln_n58_pmu_discovery_pending(void);
uint32_t ln_n58_pmu_deadline(void);
void ln_n58_pmu_diagnostics(uint32_t out[14]);
/* Candidate responder's stable control snapshot only; never part selection or
 * codec/rail/reset/clock writes. Registers2..8 are configuration, not events. */
void ln_n58_codec_observation(uint32_t out[14]);
#endif
