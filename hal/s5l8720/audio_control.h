#ifndef LINNET_N58_AUDIO_CONTROL_H
#define LINNET_N58_AUDIO_CONTROL_H
#include <stdint.h>
#include <stdbool.h>
/* Explicit candidate-only native control: initialize a supported rate muted,
 * stop an idle output (rate0), or play one bounded normal headphone UI click
 * (value1, conservative gain, live jack required, output fully stopped first).
 * Value2 performs a muted CPU-fed zero-sample serial-clock check, with no DMA
 * channel armed. Values0x1000..0x1008 use the same feedback path at the nine
 * supported sample rates. No host PCM or preferences.
 * Never interrupt an active media stream. Completion describes the request,
 * not audible output qualification; read the fault/interrupt counters too.
 * USB queues work; the foreground owner performs all codec transactions. */
bool ln_n58_audio_request(uint32_t rate);
void ln_n58_audio_control_poll(void);
void ln_n58_audio_diagnostics(uint32_t out[14]);
/* Existing stream counters/timing; during media playback the ordinary snapshot
 * also reads its bounded DMA cursor. No codec transaction or register write. */
void ln_n58_audio_timing_diagnostics(uint32_t out[14]);
/* Candidate library/player progress only. No names, paths, metadata or I/O. */
void ln_n58_music_diagnostics(uint32_t out[14]);
/* Foreground-latched codec readback after feedback: mask, admitted, register
 * values listed in audio.c. The USB handler performs no codec transaction. */
void ln_n58_audio_register_diagnostics(uint32_t out[14]);
/* Latched GPIO reset assertion/release proof; reading performs no MMIO. */
void ln_n58_audio_reset_diagnostics(uint32_t out[14]);
/* Foreground captures at successful codec initialization, before DMA: selector0
 * uses the codec readback layout; selector1 holds clock gates and pin modes.
 * Reads perform no I/O. A newly accepted request clears the previous capture. */
void ln_n58_audio_initial_diagnostics(unsigned selector,uint32_t out[14]);
#endif
