#ifndef LINNET_N58_PCM_DMA_H
#define LINNET_N58_PCM_DMA_H
#include <stdint.h>
#include <stdbool.h>
/* Channel0 is exclusively the native audio owner. Sources must be inside
 * the audio reservation and remain immutable until completion/verified stop. */
bool ln_n58_pcm_begin(const int16_t *samples,uint32_t frames);
bool ln_n58_pcm_rearm(const int16_t *samples,uint32_t frames);
bool ln_n58_pcm_stop(void);
bool ln_n58_pcm_release(void);
void ln_n58_pcm_interrupt(bool enabled);
void ln_n58_pcm_status(uint32_t out[5]);
bool ln_n58_pcm_idle(void);
/* Explicit muted candidate probe: two CPU-written zero samples, no armed DMA
 * channel. Caller must own initialized I2S with all analog outputs muted. */
bool ln_n58_pcm_serial_probe(void);
void ln_n58_pcm_serial_diagnostics(uint32_t out[14]);
/* Latched admission evidence only; this call reads no peripheral register.
 * reason0 admitted,1 CPU/quarantine,2 peripheralID,3 cellID,4 inherited channels,
 *5 pending terminal,6 pending error,7 endian,8 source bounds. Remaining words:
 * attempts,PID,CID,enabled,TC,error,configuration,gate before/ungated,source,
 * frames,current owned flags,restored gate proof after refusal. */
void ln_n58_pcm_diagnostics(uint32_t out[14]);
/* Latched after start or before stop-timeout quarantine; no live MMIO read by
 * USB. Phase, enabled, rawTC/error, channel config/src/dst/control, I2S
 * clock/config/command/status/divider, MCLK control. */
void ln_n58_pcm_transfer_diagnostics(uint32_t out[14]);
#endif
