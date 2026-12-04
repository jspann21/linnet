#ifndef LINNET_N58_NATIVE_WAL_VERIFY_H
#define LINNET_N58_NATIVE_WAL_VERIFY_H
#include <stdbool.h>
#include <stdint.h>
#include "boot/include/sha256.h"
#include "boot/include/linnet_bytes.h"

#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_matches(const void *,unsigned,const uint8_t expected[32]);
bool ln_n58_wal_has_data_readbacks(unsigned ce,uint32_t row,const uint8_t *frame,unsigned bytes);
void ln_n58_wal_observe_erased_block(unsigned ce,unsigned block,unsigned bytes);
bool ln_n58_wal_merge_program_order(unsigned ce,uint32_t row,const uint8_t *frame,unsigned bytes,
    uint32_t *epoch,unsigned *page);
void ln_n58_wal_seal(const void *,unsigned,uint8_t digest[32]);
/* Encoded NAND frame only. Return its previous fresh SHA after checking both
 * private witnesses, or compute a fresh SHA when either check misses. */
void ln_n58_wal_encoded_digest(const uint8_t *,unsigned,uint8_t digest[32]);
/* OS-local allocator proof. SHA-256 binds the inventory header to ordered
 * SHA-256 leaves covering all entries. No digest is stored on NAND. */
bool ln_n58_wal_index_digest(const void *header,unsigned header_bytes,
    const void *entries,unsigned entry_bytes,const uint8_t *expected,uint8_t *result);
#else
static inline void ln_n58_wal_seal(const void *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static inline bool ln_n58_wal_matches(const void *p,unsigned n,const uint8_t expected[32]){
    uint8_t sha[32];ln_n58_wal_seal(p,n,sha);return ln_bytes_equal(sha,expected,32)!=0;
}
#endif
#endif
