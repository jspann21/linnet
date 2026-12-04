#ifndef LINNET_N58_NATIVE_WAL_RELOCATE_STAGE_H
#define LINNET_N58_NATIVE_WAL_RELOCATE_STAGE_H
#include "native_wal_relocate_plan.h"
#include "native_wal_limits.h"
#include "boot/include/sha256.h"
enum ln_n58_relocate_io { LN_N58_RELOCATE_READ=1,LN_N58_RELOCATE_WRITE };
struct ln_n58_relocate_stage {
    const struct ln_n58_relocate_plan *plan;
    int (*io)(void *,enum ln_n58_relocate_io,uint32_t,unsigned,uint8_t *);
    void *context;
    struct ln_sha256 source_hash,destination_hash;
    uint8_t expected_sha256[32],plan_sha256[32];
    uint32_t epoch,phase,index,batch,filled,verified;
    uint32_t pending_page,pending_pages,pending_op;
    uint8_t *pending_buffer;
    int error;
    bool started,active,complete,pending,canceled,unsafe_latched;
    _Alignas(32) uint8_t payload[LN_N58_WAL_RUN_PAGES][4096];
};
/* Stage ONLY into the plan's FAT-free contiguous clusters. The exclusive
 * native owner supplies current, normal WAL block I/O and lease renewal:
 * 0 polls the same request, 1 means the COMPLETE verified request and idle,
 * -1 is known failure, other negative results mean unknown completion and
 * retain every buffer until the owner's quarantine has been resolved.
 * Writes use at most the existing native run bound. The source's full file
 * hash and an independent destination read/hash must equal immutable R.
 * No FAT, directory, map, Root or recovery pin is changed; free-sector staged
 * bytes are disposable after any interruption and do not reserve clusters.
 * Complete is payload verification, never a filesystem or removal ACK.
 * No controller grant or ordinary block/USB caller is supplied here. */
bool ln_n58_relocate_stage_begin(struct ln_n58_relocate_stage *,
    const struct ln_n58_relocate_plan *,uint32_t epoch,const uint8_t expected_sha256[32],
    int (*io)(void *,enum ln_n58_relocate_io,uint32_t,unsigned,uint8_t *),void *context);
void ln_n58_relocate_stage_poll(struct ln_n58_relocate_stage *);
/* An accepted request keeps polling to terminal before cancellation retires
 * its buffer. Unknown completion never becomes a successful cancellation. */
void ln_n58_relocate_stage_cancel(struct ln_n58_relocate_stage *);
#endif
