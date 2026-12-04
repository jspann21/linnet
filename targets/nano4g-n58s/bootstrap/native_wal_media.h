#ifndef LINNET_N58_NATIVE_WAL_MEDIA_H
#define LINNET_N58_NATIVE_WAL_MEDIA_H
#include <stdbool.h>
#include <stdint.h>
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* The caller owns a readable RAM span of exactly bytes, including spare. */
bool ln_n58_wal_media_erased(const uint8_t *raw,unsigned bytes);
#else
static inline bool ln_n58_wal_media_erased(const uint8_t *raw,unsigned bytes){
    for(unsigned n=0;n<bytes;n++)if(raw[n]!=255u)return false;
    return true;
}
#endif
enum ln_n58_wal_media_kind {
    LN_N58_WAL_MEDIA_FF=1,LN_N58_WAL_MEDIA_OTHER=2,LN_N58_WAL_MEDIA_LEASE=3,
    LN_N58_WAL_MEDIA_HEAD=4,LN_N58_WAL_MEDIA_SNAPSHOT=5,LN_N58_WAL_MEDIA_DATA=6,
    LN_N58_WAL_MEDIA_UNREADABLE=7
};
/* Private B1/B2/B3/B4 tags are in the ten BCH-protected metadata bytes. A
 * legacy user page whose4096-byte payload resembles a private envelope stays
 * OTHER; payload magic alone never supplies namespace classification. Private
 * metadata envelopes require canonical FF bytes0..8 and the matching magic.
 * Full record CRC/SHA/installation/lease selection remain the next layer's job.
 * Physical geometry/parity come from fresh admission, not metadata or host.
 * Pure framing only, no physical source, read status, program/erase authority.
 * Decode corrects raw RAM in place and may change scratch on failure. Output
 * data and corrected count are meaningful only after a returned decoded kind
 * (OTHER also may carry decoded legacy bytes). FF needs no BCH. Buffers disjoint. */
enum ln_n58_wal_media_kind ln_n58_wal_media_decode(uint8_t *raw,unsigned physical_bytes,
    unsigned parity_bytes,uint8_t data[4096],unsigned *corrected);
bool ln_n58_wal_media_encode(enum ln_n58_wal_media_kind kind,const uint8_t data[4096],
    uint32_t lpn,uint32_t sequence,unsigned physical_bytes,unsigned parity_bytes,uint8_t *raw);
/* Verify an already issued B1 or legacy closed41 DATA program. Return0 for
 * exact physical equality or1 after at most ONE BCH correction in the entire
 * page; the complete corrected physical bytes, including metadata, parity and
 * unused spare, must equal the retained encoded source. Other tags, excessive
 * correction, unknown payloads and malformed geometry refuse. Raw is scratch
 * and may change on refusal. No read retry, NAND callback or allocation grant.
 * Metadata publication uses its separate pristine readback barriers. */
int ln_n58_wal_media_data_readback(uint8_t *raw,const uint8_t *expected,
    unsigned physical_bytes,unsigned parity_bytes);
#endif
