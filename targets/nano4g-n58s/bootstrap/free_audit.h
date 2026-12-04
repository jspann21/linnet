#ifndef LINNET_N58_FREE_AUDIT_H
#define LINNET_N58_FREE_AUDIT_H
#include <stdbool.h>
#include <stdint.h>
/* Complete raw observation of an independently reconciled free set. This
 * evidence is neither an erase grant nor a substitute for crash recovery.
 * The caller resolves every CE through the admitted VFL and excludes factory
 * special/bad records before beginning. Never scan only block endpoints. */
struct ln_n58_free_audit_plan {
    uint32_t epoch,source_seal,chip_count,physical_blocks,physical_bytes,count;
    uint16_t virtual_blocks[20],physical[20][4];
};
struct ln_n58_free_audit {
    struct ln_n58_free_audit_plan plan;
    uint32_t phase,error,observed,block,page,erased_mask,nonblank_mask,failed_mask;
    uint32_t first_bad_block,first_bad_page,first_status;
};
/* Disjoint caller-owned values; phase 1 running, 2 complete, 3 refused.
 * Invalidate on any new mount or metadata mutation. No NAND I/O here. */
bool ln_n58_free_audit_begin(struct ln_n58_free_audit *,const struct ln_n58_free_audit_plan *);
bool ln_n58_free_audit_next(const struct ln_n58_free_audit *,unsigned *ce,unsigned *row);
/* Exactly one raw physical page, including all spare bytes, in next() order.
 * A failed read is recorded without inspecting stale raw memory. */
bool ln_n58_free_audit_page(struct ln_n58_free_audit *,unsigned ce,unsigned row,
                            uint32_t status,const uint8_t *raw);
void ln_n58_free_audit_status(const struct ln_n58_free_audit *,uint32_t out[14]);
#endif
