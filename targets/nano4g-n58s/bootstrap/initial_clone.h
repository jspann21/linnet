#ifndef LINNET_N58_INITIAL_CLONE_H
#define LINNET_N58_INITIAL_CLONE_H
#include "initial_witness.h"
#include "boot/include/sha256.h"
enum ln_n58_initial_clone_phase {
    LN_N58_CLONE_OFF,LN_N58_CLONE_RING_FF,LN_N58_CLONE_AUDIT,
    LN_N58_CLONE_PREPARE,LN_N58_CLONE_STATUS,LN_N58_CLONE_VERIFY,
    LN_N58_CLONE_FULL_VERIFY,LN_N58_CLONE_NEEDS_REINVENTORY,LN_N58_CLONE_FENCED
};
enum ln_n58_initial_clone_read_status {
    LN_N58_CLONE_READ_IDLE=1,LN_N58_CLONE_READ_FAILED=2,LN_N58_CLONE_READ_UNSAFE=3
};
struct ln_n58_initial_clone_read {
    const uint8_t *raw;
    uint32_t ce,row,sequence,status;
};
struct ln_n58_initial_clone {
    struct ln_n58_initial_witness plan;
    struct ln_sha256 source_hash;
    uint8_t source_page_sha256[128][32],scratch[4352],decoded[4096];
    uint32_t epoch,phase,index,attempts,error,last_read_sequence,max_usn;
    bool started,active,unsafe_latched,successor_started;
};
/* CPU-only verification, no IO callbacks, hardware commands or write lease.
 * The future native owner must FIRST independently admit the fixed plan,
 * exclusively own the controller, write/verify both NEW intents, and execute
 * actual whole erases of the unused spare and strictly inactive ring. FF alone
 * never proves an erase generation. A cold intent cannot call this entry as a
 * recovery grant. ZERO once after reset; begin cannot restart a used lifetime.
 * Only the bounded pristine, populated, closed BASE on CE3 is supported here.
 * This component ends BEFORE any VFL publication, requiring fresh native ring,
 * seed, ownership and complete-copy evidence. It neither remaps nor retires.
 * No hardware/USB/startup owner is bound to this module.
 *
 * SOURCE_PAGES binding: SHA256("LNN4SRC1" || LE32(ce,oldPB,physicalBytes,128)
 * || for page0..127: LE32(oldPB*128+page) || SHA256(complete physical raw)).
 * All physical bytes, including protected metadata and padding, are included. */
bool ln_n58_initial_clone_begin(struct ln_n58_initial_clone *clone,
    const struct ln_n58_initial_witness *plan,uint32_t epoch,uint32_t max_usn);
/* All buffers are disjoint and retained exclusively. Native acquisition must
 * supply independent reads with strictly increasing sequence IDs in this RAM
 * epoch; IDs and status are not host attestations. RING_FF takes two reads of
 * the indexed destination-ring page. Other read phases take source twice then
 * destination twice. PREPARE consumes the next page attempt before a future
 * owner submits its one program. The STATUS phase accepts no read event. */
bool ln_n58_initial_clone_observe(struct ln_n58_initial_clone *clone,uint32_t epoch,
    const struct ln_n58_initial_clone_read *reads,unsigned count);
/* Future native backend status only. Status1 plus known idle advances to
 * independent readback; any other status consumes/fences this operation.
 * This CPU function does not perform or authorize the actual program. */
bool ln_n58_initial_clone_program_result(struct ln_n58_initial_clone *clone,
    uint32_t epoch,uint32_t status,bool known_idle);
#endif
