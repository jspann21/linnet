#ifndef LINNET_ARM1176_PERFORMANCE_H
#define LINNET_ARM1176_PERFORMANCE_H
#include <stdint.h>
enum ln_arm1176_measure_result {
    LN_ARM1176_MEASURE_UNAVAILABLE,LN_ARM1176_MEASURED,
    LN_ARM1176_MEASURE_FAILED,LN_ARM1176_MEASURE_RESTORE_FAILED
};
/* Explicit startup candidate only: physical cache-off SVC, IRQ/FIQ masked,
 * qualified microsecond timer, and no inherited performance-monitor owner.
 * Temporarily owns all three counters, restores their exact saved values and
 * control, and never changes a clock, gate, interrupt route or PMU rail. */
enum ln_arm1176_measure_result ln_arm1176_measure_clock(uint32_t (*time_us)(void),uint32_t *khz);
void ln_arm1176_performance_diagnostics(uint32_t out[14]);
#endif
