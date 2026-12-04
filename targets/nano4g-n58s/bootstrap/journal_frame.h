#ifndef LINNET_N58_JOURNAL_FRAME_H
#define LINNET_N58_JOURNAL_FRAME_H
#include "journal_root.h"
#define LN_N58_JOURNAL_FRAME_BYTES 1536u
/* Decoded Boot-BCH page format, not media BCH framing. Ordinal is outside the
 * canonical root identity and must match the independently selected member.
 * This codec performs no NAND operations and grants no region/write lease. */
bool ln_n58_journal_frame_encode(const uint8_t root[4096],unsigned member,uint8_t frame[1536]);
bool ln_n58_journal_frame_decode(const uint8_t frame[1536],unsigned member,uint8_t root[4096]);
#endif
