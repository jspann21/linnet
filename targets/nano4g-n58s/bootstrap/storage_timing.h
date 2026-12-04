#ifndef LINNET_N58_STORAGE_TIMING_H
#define LINNET_N58_STORAGE_TIMING_H
#include <stdint.h>
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Single foreground storage owner. Counts and sums wrap modulo 2^32.
 * Counters cover one native OS execution. Values grant no storage authority. */
struct ln_n58_storage_time {uint32_t calls,total_us;};
extern struct ln_n58_storage_time ln_n58_raw_read_time,ln_n58_page_decode_time,ln_n58_program_profile_time;
extern struct ln_n58_storage_time ln_n58_sha256_time,ln_n58_page_encode_time;
extern uint32_t ln_n58_sha256_bytes;
extern struct ln_n58_storage_time ln_n58_nand_program_time,ln_n58_witness_compare_time,ln_n58_witness_save_time;
/* Classify elapsed controller reads at the leaf. A raw reader can run inside
 * the WAL callback or the physical writer. Only the innermost role counts. */
enum ln_n58_read_role { LN_N58_READ_OTHER,LN_N58_READ_BLANK,LN_N58_READ_VERIFY };
extern enum ln_n58_read_role ln_n58_current_read_role;
extern struct ln_n58_storage_time ln_n58_read_by_role[3];
extern uint32_t ln_time_us(void);
static inline void ln_n58_storage_time_add(struct ln_n58_storage_time *t,uint32_t begin){
    uint32_t elapsed=ln_time_us()-begin;
    t->calls++;t->total_us+=elapsed;
}
#endif
#endif
