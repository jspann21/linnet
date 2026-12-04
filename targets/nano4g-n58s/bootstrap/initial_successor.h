#ifndef LINNET_N58_INITIAL_SUCCESSOR_H
#define LINNET_N58_INITIAL_SUCCESSOR_H
#include "initial_clone.h"
#include "vfl_transition.h"
enum ln_n58_initial_successor_phase {
    LN_N58_SUCCESSOR_OFF,LN_N58_SUCCESSOR_PREPARE,LN_N58_SUCCESSOR_STATUS,
    LN_N58_SUCCESSOR_VERIFY,LN_N58_SUCCESSOR_NEEDS_DISCOVERY,LN_N58_SUCCESSOR_FENCED
};
struct ln_n58_initial_successor {
    struct ln_n58_initial_witness plan;
    uint8_t encoded[4352],encoded_sha256[32];
    uint32_t epoch,phase,index,attempts,verified_mask,last_read_sequence,error;
    bool started,active,unsafe_latched,retirement_started;
};
/* CPU-only next step after the complete source-preserving clone. No IO,
 * hardware callback, erase/program lease or cold continuation grant exists.
 * The future native owner must first re-inventory all rings, the surviving
 * seed, both newly verified intents and unchanged ownership, and rederive the
 * prepared successor from the live admitted original context and factory.
 * These inputs alone cannot establish those physical prerequisites.
 *
 * Consume the completed clone's unique successor handoff in this same RAM
 * epoch and require exactly its bound
 * successor. Each of eight replicas consumes one attempt before its status;
 * a single valid replica can already change cold selection. Any failure ends
 * this lifetime. Neither five replicas nor an older successful copy completes
 * this verifier. Completion requires eight pristine exact independent pairs
 * and still ends BEFORE fresh discovery, file/clone proofs and intent removal.
 * CPU encoded bytes are not a DMA allocation; a future owner must copy them
 * through its separately admitted hardware reservation. No writer is bound. */
bool ln_n58_initial_successor_begin(struct ln_n58_initial_successor *,
    struct ln_n58_initial_clone *,const struct ln_n58_vfl_prepared *,uint32_t epoch);
/* Two disjoint, independently acquired reads with monotonic sequence IDs.
 * PREPARE requires FF; VERIFY requires the complete bound physical frame.
 * Native acquisition supplies status/address/sequence; these are not host
 * attestations. STATUS accepts only the separately returned program result. */
bool ln_n58_initial_successor_observe(struct ln_n58_initial_successor *,uint32_t epoch,
    const struct ln_n58_initial_clone_read *,unsigned count);
bool ln_n58_initial_successor_program_result(struct ln_n58_initial_successor *,
    uint32_t epoch,uint32_t status,bool known_idle);
#endif
