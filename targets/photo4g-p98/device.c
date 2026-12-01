#include <stdbool.h>
#include <stdint.h>
#include "hal/api/platform.h"
#include "hal/pp502x/target.h"

#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))

bool ln_target_battery_charging(void)
{
    /* P98 exposes the active-low charger state through GPO32 input bit 0. */
    REG(0x70000088u) = 0;
    return !(REG(0x70000088u) & 1u);
}

void ln_target_input_prepare(void) {
#if defined(LINNET_IMAGE_OS)
    ln_platform_click_stop();
#endif
}

#include "targets/ipod4g-common/wiring.inc"
