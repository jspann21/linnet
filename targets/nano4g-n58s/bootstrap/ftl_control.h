#ifndef LINNET_N58_FTL_CONTROL_H
#define LINNET_N58_FTL_CONTROL_H
#include <stdint.h>
#include <stdbool.h>
/* Read-only committed-state admission. A clean context is necessary but not
 * sufficient for allocation: its referenced maps and free-block ownership
 * still need admission. This API never grants program/erase authority. */
struct ln_n58_ftl_control {
    uint32_t phase,error,usable,pages,scanned,commit_page,commit_usn;
    uint32_t latest_page,latest_usn,minimum,maximum,block_usn;
    uint32_t references_checked,ownership_ready;
    uint16_t controls[3],free_count,free_head;
    /* First physically erased page per control block, or pages when full.
     * Valid only after complete admission. This is not program authority. */
    uint16_t append_page[3];
    uint8_t latest_type,have_sequence,have_commit,block_blank;
    uint8_t *context; /* Caller-owned complete 4096-byte committed context. */
    uint32_t active_logs,scratch_class,scratch_owner;
    uint16_t log_current[17];
    uint8_t log_positions[17][64];
};
void ln_n58_ftl_control_begin(struct ln_n58_ftl_control *state,uint32_t usable,
                              uint32_t superblock_pages,const uint16_t controls[3],
                              uint8_t context[4096]);
/* Every physical page in each control superblock must be observed in order,
 * including all erased tail pages. status: -1 I/O/ECC; 0 erased; 1 decoded. */
void ln_n58_ftl_control_page(struct ln_n58_ftl_control *state,uint32_t page,int status,
                             const uint8_t metadata[10],const uint8_t data[4096]);
void ln_n58_ftl_control_finish(struct ln_n58_ftl_control *state);
unsigned ln_n58_ftl_control_reference_count(const struct ln_n58_ftl_control *state);
bool ln_n58_ftl_control_reference(const struct ln_n58_ftl_control *state,unsigned index,
                                  uint32_t *page,unsigned *type,unsigned *part);
void ln_n58_ftl_control_reference_admit(struct ln_n58_ftl_control *state,unsigned index,
                                        int status,const uint8_t metadata[10],
                                        const uint8_t data[4096],uint16_t map[8192]);
void ln_n58_ftl_control_ownership(struct ln_n58_ftl_control *state,
                                  const uint16_t map[8192],uint8_t occupied[8192]);
void ln_n58_ftl_control_status(const struct ln_n58_ftl_control *state,uint8_t out[64]);
void ln_n58_ftl_control_logs(const struct ln_n58_ftl_control *state,uint32_t out[16]);
void ln_n58_ftl_control_append(const struct ln_n58_ftl_control *state,uint32_t out[14]);
#endif
