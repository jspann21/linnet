#ifndef LINNET_N58_LCD_H
#define LINNET_N58_LCD_H
#include <stdbool.h>
#include <stdint.h>
enum ln_n58_panel_phase {LN_N58_PANEL_CLOSED,LN_N58_PANEL_WAKING,
    LN_N58_PANEL_READY,LN_N58_PANEL_WRITING,LN_N58_PANEL_FAILED,
    LN_N58_PANEL_SLEEPING,LN_N58_PANEL_ASLEEP};
struct ln_n58_panel_status {
    uint32_t phase,error,pixels_completed,frames_completed;
    uint8_t identity[4],power,pixel_format,display_on,reserved;
};
/* B3 inherited/soft-reset configuration only. Other identities and cold-start
 * vendor initialization remain unqualified and cannot select this driver. */
bool ln_n58_panel_begin(void);
void ln_n58_panel_poll(uint32_t pixel_budget);
/* Caller retains an immutable contiguous RGB565 rectangle through completion. */
bool ln_n58_panel_submit(uint16_t x,uint16_t y,uint16_t width,uint16_t height,const uint16_t *pixels);
/* Same immutable rectangle, with stride measured in RGB565 pixels. The caller
 * retains all rows through completion; no row may be shorter than width. */
bool ln_n58_panel_submit_strided(uint16_t x,uint16_t y,uint16_t width,uint16_t height,
    const uint16_t *pixels,uint16_t stride);
bool ln_n58_panel_show(void);
bool ln_n58_panel_sleep(void);
bool ln_n58_panel_resume(void);
bool ln_n58_panel_close(void);
bool ln_n58_panel_active(void);
void ln_n58_panel_snapshot(struct ln_n58_panel_status *out);
#endif
