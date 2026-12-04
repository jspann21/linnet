#ifndef LINNET_S5L8720_LCD_BUS_H
#define LINNET_S5L8720_LCD_BUS_H
#include <stdbool.h>
#include <stdint.h>
/* One exclusive native owner. Close restores saved bus/pin state, preserving
 * clock gates acquired by other drivers after open. All FIFO waits are bounded
 * by the qualified Timer E and a finite instruction budget. */
bool ln_s5l8720_lcd_open(void);
bool ln_s5l8720_lcd_close(void);
bool ln_s5l8720_lcd_active(void);
bool ln_s5l8720_lcd_command(uint8_t command,const uint8_t *data,uint32_t bytes);
bool ln_s5l8720_lcd_read(uint8_t command,uint8_t *data,uint32_t bytes);
bool ln_s5l8720_lcd_pixels_begin(void);
bool ln_s5l8720_lcd_pixel(uint16_t pixel);
/* At most 512 pixels and about 1 ms of healthy FIFO progress per call. A
 * partial success exhausts the time budget; a false result retains the exact
 * completed prefix for diagnostics. Caller retains the remainder. */
bool ln_s5l8720_lcd_write(const uint16_t *pixels,uint32_t count,uint32_t *written);
/* Same bounded chunk, using the panel turn's time origin sampled before packing.
 * Caller checks the remaining shared budget before entering this chunk. */
bool ln_s5l8720_lcd_write_timed(const uint16_t *pixels,uint32_t count,uint32_t *written,uint32_t began);
bool ln_s5l8720_lcd_pixels_end(void);
/* Last bounded read's raw receive words; passive diagnostic, no bus access. */
void ln_s5l8720_lcd_read_trace(uint32_t out[4]);
void ln_s5l8720_lcd_read_context(uint32_t out[8]);
#endif
