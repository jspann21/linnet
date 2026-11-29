#include "lcd.h"
#include "hal/api/display.h"
#include "hal/api/platform.h"
#include "hal/pp502x/display_internal.h"
#include "boot/include/linnet_boot.h"

#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define MB(o) REG(LINNET_DISPLAY_MAILBOX + (o))
static bool clock_park_owned, cop_capable;
static uint32_t cop_error;
static void barrier(void) { __asm__ volatile("" ::: "memory"); }
#include "hal/pp502x/cop_control.inc"

static uint16_t frame[LINNET_DISPLAY_PIXELS] __attribute__((aligned(32)));
static uint16_t published[LINNET_DISPLAY_PIXELS] __attribute__((aligned(32)));
static struct ln_display_metrics metrics;
static bool initialized, dirty, direct;
static uint32_t cursor, started;

bool ln_display_init(void)
{
    cop_capable = cop_probe();
    if (!pause_worker(true)) return false;
    MB(LN_DISPLAY_ENABLED) = 0;
    if (!pause_worker(false)) return false;
    ++metrics.generation;
    initialized = dirty = true;
    return true;
}

uint32_t ln_display_init_error(void) { return initialized ? 0 : cop_error; }
uint16_t *ln_display_framebuffer(void) { return direct ? 0 : frame; }
uint16_t *ln_display_direct_framebuffer(void)
{
    if (!initialized || direct || metrics.queued_jobs) return 0;
    dirty = direct = true;
    return frame;
}

bool ln_display_damage(int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (!initialized || w <= 0 || h <= 0 || x >= (int32_t)LINNET_LCD_WIDTH ||
        y >= (int32_t)LINNET_LCD_HEIGHT || x <= -w || y <= -h) return false;
    dirty = true;
    return true;
}

bool ln_display_present(void)
{
    if (!initialized || !dirty || metrics.queued_jobs) return false;
    for (unsigned i = 0; i < LINNET_DISPLAY_PIXELS; ++i) published[i] = frame[i];
    dirty = direct = false;
    ++metrics.frames_submitted;
    metrics.queued_jobs = metrics.queue_high_water = 1;
    started = ln_time_us();
    cursor = 0;
    return true;
}

bool ln_display_service(uint32_t pairs)
{
    if (!initialized) return false;
    if (pairs > 256) pairs = 256;
    while (metrics.queued_jobs && pairs) {
        unsigned x = cursor % LINNET_LCD_WIDTH;
        unsigned y = cursor / LINNET_LCD_WIDTH;
        unsigned count = LINNET_LCD_WIDTH - x;
        if (count > pairs * 2) count = pairs * 2;
        if (!ln_nano_lcd_span(x, y, published + cursor, count)) {
            ++metrics.failures;
            metrics.last_error = 1;
            metrics.queued_jobs = 0;
            dirty = true;
            return false;
        }
        cursor += count;
        pairs -= count / 2;
        metrics.pairs_written += count / 2;
        if (cursor == LINNET_DISPLAY_PIXELS) {
            ++metrics.frames_completed;
            ++metrics.jobs_completed;
            metrics.queued_jobs = 0;
            uint32_t elapsed = ln_time_us() - started;
            if (elapsed > metrics.max_present_us) metrics.max_present_us = elapsed;
        }
    }
    return true;
}

bool ln_display_quiesce(void)
{
    if (!initialized) return true;
    metrics.queued_jobs = 0;
    dirty = true;
    direct = false;
    return pause_worker(true);
}

bool ln_display_reset(void)
{
    if (!ln_display_quiesce() || !pause_worker(false)) return false;
    ++metrics.resets;
    ++metrics.generation;
    return true;
}

void ln_display_presentation_snapshot(struct ln_display_presentation *out)
{
    if (out) *out = (struct ln_display_presentation){metrics.frames_submitted,
        metrics.frames_completed, metrics.failures, metrics.resets, metrics.generation};
}
void ln_display_get_metrics(struct ln_display_metrics *out) { if (out) *out = metrics; }
const uint16_t *ln_display_snapshot(void) { return initialized && !direct ? published : 0; }
uint32_t ln_display_snapshot_crc32(void)
{
    return ln_display_snapshot() ? ln_crc32((const uint8_t *)published, sizeof published) : 0;
}
size_t ln_display_capture(uint8_t *out, size_t capacity)
{
    if (!out || capacity < sizeof published || !ln_display_snapshot()) return 0;
    for (unsigned i = 0; i < sizeof published; ++i) out[i] = ((const uint8_t *)published)[i];
    return sizeof published;
}
bool ln_display_busy(void) { return metrics.queued_jobs != 0; }
bool ln_display_cop_capable(void) { return false; }
bool ln_display_upgrade_blit(void) { return false; }
void ln_display_column_mode(bool enabled) { (void)enabled; }
void ln_display_sync_irq(void) {}
bool ln_display_diagnostic(uint32_t pattern)
{
    if (pattern || !initialized || direct || metrics.queued_jobs) return false;
    for (unsigned y = 0; y < LINNET_LCD_HEIGHT; ++y) {
        for (unsigned x = 0; x < LINNET_LCD_WIDTH; ++x) {
            static const uint16_t bars[] = {0xf800, 0x07e0, 0x001f, 0xffff};
            frame[y * LINNET_LCD_WIDTH + x] = bars[x * 4 / LINNET_LCD_WIDTH];
        }
    }
    dirty = true;
    return ln_display_present();
}
uint32_t ln_display_target_diagnostics(uint32_t selector, uint32_t out[32])
{
    (void)selector; (void)out; return 0;
}
#if !defined(LINNET_PROFILE_RELEASE)
uint32_t ln_display_column_mismatches(void) { return 0; }
void ln_display_sync_diagnostics(uint32_t out[16])
{
    for (unsigned i = 0; i < 16; ++i) out[i] = 0;
    out[0] = 0x31595344u;
    out[2] = metrics.frames_completed;
    out[6] = metrics.queued_jobs;
    out[8] = metrics.frames_submitted;
    out[9] = metrics.frames_completed;
    out[10] = metrics.failures;
    out[11] = metrics.pairs_written;
    out[12] = metrics.max_present_us;
}
void ln_display_blit_diagnostics(uint32_t out[16])
{
    for (unsigned i = 0; i < 16; ++i) out[i] = 0;
}
int ln_recovery_presentation_stop(void) { return ln_display_quiesce() ? 1 : 0; }
#endif
