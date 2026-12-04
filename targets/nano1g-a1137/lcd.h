#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Pixels are native RGB565. A transfer stays within one landscape row. */
bool ln_nano_lcd_span(unsigned x, unsigned y, const uint16_t *pixels, unsigned count);
