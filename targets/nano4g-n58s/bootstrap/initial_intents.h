#ifndef LINNET_N58_INITIAL_INTENTS_H
#define LINNET_N58_INITIAL_INTENTS_H
#include "initial_successor.h"
enum ln_n58_initial_intents_phase {
    LN_N58_INTENTS_OFF,LN_N58_INTENTS_SOURCE,LN_N58_INTENTS_TARGET,
    LN_N58_INTENTS_ERASE_READY,LN_N58_INTENTS_ERASE_STATUS,LN_N58_INTENTS_FF,
    LN_N58_INTENTS_PREFIX,LN_N58_INTENTS_PREFIX_STATUS,LN_N58_INTENTS_PREFIX_VERIFY,
    LN_N58_INTENTS_REBUILT,LN_N58_INTENTS_RECORD,LN_N58_INTENTS_RECORD_STATUS,
    LN_N58_INTENTS_RECORD_VERIFY,LN_N58_INTENTS_FINAL,LN_N58_INTENTS_READY,LN_N58_INTENTS_FENCED
};
struct ln_n58_initial_intents {
    struct ln_n58_initial_witness plan;
    struct ln_sha256 hash,apple_hash;
    uint8_t boot_sha256[4][32],source_sha256[128][32],apple_sha256[32];
    uint8_t encoded[4352],encoded_sha256[32],logical[1536];
    uint8_t *prefix;
    uint32_t prefix_bytes,apple_bytes,epoch,phase,member,index,final_ce;
    uint32_t erased_mask,intent_attempts,verified_mask,prefix_attempts[2],last_read_sequence,error;
    bool started,active,unsafe_latched,retiring,retired;
};
/* CPU-only, no hardware callbacks or startup caller. The future native owner
 * must FIRST derive and exclusively seal the complete plan, all ownership,
 * file/R pins, source/spare/inactive-ring/seed proofs and the authenticated
 * canonical four-bank boot preimage. No decoded cold intent can begin here.
 * Only CE1/CE2 can be erased/rebuilt; canonical CE3 and primary CE0 are read.
 * The caller retains exclusive disjoint prefix storage of prefix_rows*1536
 * bytes. This verifier fills it from independently read pristine CE3 pages.
 *
 * BOOT_PREIMAGE binding is SHA256("LNN4BOT1" || LE32(physicalBytes,128,4,0)
 * || four ordered complete physical boot-block SHA256 values). The native
 * caller must independently authenticate those blocks against its installation.
 * Supplied hashes alone are never physical evidence or an erase lease.
 *
 * Each target must exactly match the original clean preimage before a real
 * whole erase. Erase and program attempts are consumed before their backend
 * results. Known successful erase plus independent whole-FF verification is
 * mandatory even for an already FF tail. Every restored prefix page requires
 * unchanged CE3 source and exact independent readbacks. Two new fixed intents
 * and a final complete four-bank inspection precede READY. Any failure fences
 * the lifetime; READY still confers no raw-storage or clone permission. */
bool ln_n58_initial_intents_begin(struct ln_n58_initial_intents *,
    const struct ln_n58_initial_witness *,uint32_t epoch,
    const uint8_t boot_sha256[4][32],const uint8_t apple_sha256[32],unsigned apple_bytes,
    uint8_t *prefix,unsigned capacity);
/* CPU-only retirement, still no I/O or physical authority. The native owner
 * must FIRST freshly rediscover all eight exact selected successor copies,
 * prove permanent old-PB exclusion, source/clone and all512 logical pages,
 * authenticate R/pins and all nine files, and inspect the complete boot banks.
 * A higher mapper epoch alone supplies none of those proofs. Recheck that
 * postcondition before EACH secondary erase. No cold intent can enter here.
 *
 * Consume the completed live successor's unique handoff. Reuse the retained
 * authenticated CE3 prefix and original physical preimages. CE1's whole
 * witness-bearing block must match before its fresh erase; restore only its
 * prefix and verify its complete clean block before admitting CE2. No intent
 * is programmed during retirement. Both complete clean secondaries and the
 * unchanged CE0/CE3 hashes precede retired=true. Any failure fences the job;
 * an incomplete prefix or lost acknowledgement never authorizes a retry. */
bool ln_n58_initial_intents_retire_begin(struct ln_n58_initial_intents *,
    struct ln_n58_initial_successor *,uint32_t freshly_discovered_epoch);
/* SOURCE/TARGET/FF/REBUILT/RECORD/RECORD_VERIFY/FINAL take two independent
 * reads. PREFIX/PREFIX_VERIFY take source CE3 twice, then target twice.
 * Fixed addresses derive from member/index; no host address/payload is used.
 * Native acquisition supplies monotonic IDs, known-idle status and buffers. */
bool ln_n58_initial_intents_observe(struct ln_n58_initial_intents *,uint32_t epoch,
    const struct ln_n58_initial_clone_read *,unsigned count);
/* Consume this member's erase attempt before issuing its one actual erase. */
bool ln_n58_initial_intents_prepare_erase(struct ln_n58_initial_intents *,uint32_t epoch);
bool ln_n58_initial_intents_erase_result(struct ln_n58_initial_intents *,uint32_t epoch,
    uint32_t status,bool known_idle);
bool ln_n58_initial_intents_program_result(struct ln_n58_initial_intents *,uint32_t epoch,
    uint32_t status,bool known_idle);
#endif
