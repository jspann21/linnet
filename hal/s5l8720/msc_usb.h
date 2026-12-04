#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
/* Exclusive native MSC transport. Installation-derived serial, not a hardware ID. */
bool ln_n58_msc_init(const char *stable_serial);
bool ln_n58_msc_poll(void);
bool ln_n58_msc_connected(void);
bool ln_n58_msc_rx_pending(void);
uint32_t ln_n58_msc_generation(void);
void ln_n58_msc_irq_enable(void);
void ln_n58_msc_diagnostics(uint32_t output[8]);
size_t ln_n58_msc_read(uint8_t *output, size_t capacity);
void ln_n58_msc_rx_hint(uint32_t remaining);
size_t ln_n58_msc_write(const uint8_t *input, size_t length);
bool ln_n58_msc_flush(uint32_t deadline_us);
bool ln_n58_msc_stop(void);
uint32_t ln_n58_msc_stop_diagnostics(void);
void ln_n58_msc_disconnect(void);
void ln_n58_msc_trace(uint32_t output[64]);
void ln_n58_msc_capture(uint32_t reason,const volatile uint32_t disk[16]);
bool ln_n58_msc_storage_init(const char *serial);
size_t ln_n58_msc_storage_read(uint8_t *data,size_t size);
bool ln_n58_msc_storage_write(const uint8_t *data,size_t size);
void ln_n58_msc_stall(bool input);
bool ln_n58_msc_storage_reset_pending(void);
bool ln_n58_msc_storage_reset_complete(void);
