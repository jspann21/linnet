/* M25 board wiring. Register provenance is in README.md alongside this target. */
#include "hal/pp502x/target.h"
#include "hal/api/power.h"
#include "hal/api/core.h"
#include "hal/api/input.h"
#include "hal/api/platform.h"
#if defined(LINNET_IMAGE_OS)
#include "targets/video5g-m25/coprocessor.h"
#endif
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
void ln_target_ata_power(bool on){
    if(on){
        REG(0x70000080u)&=~0x40000000u;
        (void)ln_core_delay_us(5000u);
        REG(0x6000600cu)|=0x02000000u;
        REG(0x6000d088u)=0;REG(0x6000d08cu)=0;
        REG(0x6000d100u)&=~0xbfu;REG(0x6000d108u)&=~0x1fu;
    }else{
        REG(0x6000600cu)&=~0x02000000u;
        (void)ln_core_delay_us(10u);
        REG(0x6000d088u)=0xffu;REG(0x6000d08cu)=0xffu;
        REG(0x6000d100u)|=0xbfu;REG(0x6000d108u)|=0x1fu;
        REG(0x70000080u)|=0x40000000u;
    }
}
#include "hal/pp5022/ipod_wiring.inc"

void ln_target_backlight(bool on,uint8_t brightness){
#if defined(LINNET_IMAGE_OS)
    if(ln_m25_coprocessor_display_blanked())on=false;
#endif
    pp5022_backlight(on,brightness);
}
