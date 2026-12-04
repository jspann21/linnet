/* Board policy for the first-generation iPod nano. */
#include "hal/pp502x/target.h"
#include "hal/api/power.h"
#include "hal/api/ata.h"
#include "hal/api/core.h"
#include "hal/api/input.h"
#include "hal/api/platform.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#include "hal/pp5022/ipod_wiring.inc"

void ln_target_backlight(bool on, uint8_t brightness)
{
    pp5022_backlight(on, brightness);
}

/* The onboard flash has no separate IDE power switch. */
void ln_target_ata_power(bool on) { (void)on; }
void ln_target_ata_classify(const char *model, uint32_t *kind, uint32_t *rpm)
{
    (void)model;
    *kind = LN_ATA_MEDIA_SOLID_STATE;
    *rpm = 0;
}

bool ln_target_ata_prepare_pio(void)
{
    /* Enter through the retail disk loader. Claim only its live, idle IDE
     * controller. Keep the inherited clock source. Issue all transfers via
     * the task-file data port with Linnet's slowest PIO timing. */
    const uint32_t ide_clock = 1u << 25;
    if (!(REG(0x6000600cu) & ide_clock) || (REG(0x60006004u) & ide_clock))
        return false;
    if (REG(0xc3000400u) & 1u)
        return false;
    REG(0xc3000028u) &= ~0x8000u; /* disable DMA requests */
    REG(0xc3000000u) = 0xc293u;   /* host PIO mode 0 */
    return true;
}
