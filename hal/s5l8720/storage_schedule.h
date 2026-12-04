#ifndef LINNET_N58_STORAGE_SCHEDULE_H
#define LINNET_N58_STORAGE_SCHEDULE_H
#include <stdbool.h>
#include <stdint.h>
/* Give NAND one bounded service opportunity after a frame drains, before the
 * executive immediately queues another. False means a short sensor read owns
 * the foreground slice; the next render waits for that read and NAND's turn. */
bool ln_n58_storage_frame_gap(uint32_t now);
void ln_n58_storage_schedule_snapshot(uint32_t words[4]);
/* First failed read, retained across mapper recovery; no I/O in this getter. */
void ln_n58_storage_failure_snapshot(uint32_t words[14]);
#endif
