#ifndef LINNET_N58_BOOT_TRACE_H
#define LINNET_N58_BOOT_TRACE_H
#include <stdint.h>
#ifdef LINNET_N58_BOOT_TRACE
void ln_n58_trace_start(void);
void ln_n58_trace(unsigned,uint32_t);
void ln_n58_trace_usb(unsigned,uint32_t);
void ln_n58_trace_pmu(unsigned,const uint8_t out[64]);
void ln_n58_trace_read(unsigned,uint8_t out[64]);
#else
/* Small install candidates keep the bounded USB guards while omitting the
 * separate startup recorder. Diagnostic images enable it explicitly. */
static inline void ln_n58_trace_start(void){}
static inline void ln_n58_trace(unsigned stage,uint32_t detail){(void)stage;(void)detail;}
static inline void ln_n58_trace_usb(unsigned stage,uint32_t detail){(void)stage;(void)detail;}
static inline void ln_n58_trace_pmu(unsigned slot,const uint8_t out[64]){(void)slot;(void)out;}
#endif
#endif
