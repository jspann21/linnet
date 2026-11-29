#include "lcd.h"
#include "hal/api/platform.h"
#include "hal/api/core.h"
#include "hal/pp502x/target.h"
#include "hal/pp502x/disk_screen.h"

#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define PORT    REG(0x70008a0cu)
#define CONTROL REG(0x70008a20u)
#define CONFIG  REG(0x70008a24u)
#define FIFO    REG(0x70008b00u)

static uint32_t trace[8];

static bool wait_bits(volatile uint32_t *reg, uint32_t mask, uint32_t value,
                      uint32_t start)
{
    for (unsigned budget = 100000; budget; --budget) {
        if ((*reg & mask) == value) return true;
        if (ln_time_us() - start >= 20000u) break;
    }
    trace[1]++;
    trace[5] = CONTROL;
    trace[6] = CONFIG;
    trace[7] = PORT;
    return false;
}

static bool command(unsigned index, unsigned value, uint32_t start)
{
    if (!wait_bits(&PORT, 0x80000000u, 0, start)) return false;
    PORT = 0x80000000u;
    PORT = 0x80000000u | index;
    if (!wait_bits(&PORT, 0x80000000u, 0, start)) return false;
    PORT = 0x81000000u | (value >> 8);
    PORT = 0x81000000u | (value & 255);
    return true;
}

static uint16_t bus_pixel(uint16_t pixel)
{
    return (uint16_t)((pixel >> 8) | (pixel << 8));
}

bool ln_nano_lcd_span(unsigned x, unsigned y, const uint16_t *pixels, unsigned count)
{
    if (!pixels || !count || count % 2 || x >= LINNET_LCD_WIDTH ||
        y >= LINNET_LCD_HEIGHT || count > LINNET_LCD_WIDTH - x) return false;
    uint32_t start = ln_time_us();
    /* Apple's loader initializes the panel. Its window increments in X first. */
    if (!command(0x44, ((x + count - 1) << 8) | x, start) ||
        !command(0x45, (y << 8) | y, start) ||
        !command(0x21, (y << 8) | x, start) ||
        !wait_bits(&PORT, 0x80000000u, 0, start)) goto failed;
    PORT = 0x80000000u;
    PORT = 0x80000022u;
    if (!wait_bits(&PORT, 0x80000000u, 0, start)) goto failed;
    CONTROL = 0x10000080u;
    CONFIG = 0xc0010000u | (count * 2 - 1);
    CONTROL = 0x34000000u;
    for (unsigned i = 0; i < count; i += 2) {
        if (!wait_bits(&CONTROL, 0x01000000u, 0x01000000u, start)) goto failed;
        FIFO = bus_pixel(pixels[i]) | ((uint32_t)bus_pixel(pixels[i + 1]) << 16);
    }
    if (!wait_bits(&CONTROL, 0x04000000u, 0x04000000u, start)) goto failed;
    CONFIG = 0;
    trace[2] = ln_time_us() - start;
    trace[3] += count / 2;
    return true;
failed:
    CONFIG = 0;
    return false;
}

#include "hal/pp502x/boot_text_pixels.inc"

static bool draw(uint16_t color, const char (*lines)[24], bool disk, bool symbol)
{
    uint16_t row[LINNET_LCD_WIDTH];
    for (unsigned y = 0; y < LINNET_LCD_HEIGHT; ++y) {
        for (unsigned x = 0; x < LINNET_LCD_WIDTH; ++x) {
            if (disk) row[x] = ln_pp_disk_screen_pixel(LINNET_LCD_WIDTH, LINNET_LCD_HEIGHT,
                                                        x, y, symbol);
            else if (lines) row[x] = text_pixel(lines, x * 160 / LINNET_LCD_WIDTH,
                                                 y * 128 / LINNET_LCD_HEIGHT) ? 0x2104u : 0xffffu;
            else row[x] = color;
        }
        if (!ln_nano_lcd_span(0, y, row, LINNET_LCD_WIDTH)) return false;
        /* Disk Mode draws uncached before its USB service loop starts. */
        if (disk) ln_core_watchdog_feed();
    }
    return true;
}

bool ln_lcd_fill(uint16_t color) { return draw(color, 0, false, false); }
bool ln_target_disk_screen(bool symbol) { return draw(0, 0, true, symbol); }
static bool draw_text(const char lines[7][24]) { return draw(0, lines, false, false); }
#define LINNET_BOOT_MODEL_TEXT "IPOD NANO"
#include "hal/pp502x/boot_text_screens.inc"

#if !defined(LINNET_PROFILE_RELEASE)
void ln_lcd_diagnostics(uint32_t out[8])
{
    for (unsigned i = 0; i < 8; ++i) out[i] = trace[i];
}
#endif
