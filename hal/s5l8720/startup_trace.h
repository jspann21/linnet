#pragma once
#include <stdint.h>
/* Diagnostic evidence only; this record grants no boot/storage authority. */
void ln_n58_startup_trace(uint32_t stage,uint32_t a,uint32_t b,uint32_t c);
extern volatile uint32_t ln_n58_executive_boundary;
