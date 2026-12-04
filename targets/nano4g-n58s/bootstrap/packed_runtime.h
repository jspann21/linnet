#ifndef LINNET_N58_PACKED_RUNTIME_H
#define LINNET_N58_PACKED_RUNTIME_H
#include <stdbool.h>
#include <stdint.h>
/* Original bounded LZ token stream. Eight low-bit-first flags per control byte:
 *1=literal byte;0=LE16 match ((length-3)<<12)|(distance-1). Length3..18,
 * distance1..4096. Unused final control bits are zero; no trailing bytes.
 * Both exact extents are independently pinned by the embedded build manifest.
 * Invalid streams/arguments leave the output unchanged. Integrity/readback and
 * executable-memory admission remain the caller's responsibility. */
bool ln_n58_runtime_unpack(const uint8_t *source,unsigned stored,uint8_t *output,unsigned expanded);
#endif
