#ifndef LINNET_N58_VOLUME_INITIAL_RELOCATION_H
#define LINNET_N58_VOLUME_INITIAL_RELOCATION_H
#include "initial_parameters.h"
#include "initial_witness.h"
#include "recovery_capture.h"
#include "recovery_pins.h"
#include "vfl_retirement_sequence.h"

#define LN_N58_RELOCATION_FILES 9u
struct ln_n58_relocation_file { uint32_t bytes; uint8_t sha256[32]; };
struct ln_n58_relocation_files {
    uint32_t epoch,mount_epoch;
    uint8_t proposal_sha256[32],mount_nonce[32],initializer_build_id[32];
    struct ln_n58_relocation_file file[LN_N58_RELOCATION_FILES];
    uint8_t inventory_sha256[32],seal[32];
};
/* A native FAT reader retains exclusive ownership while hashing all nine
 * fixed files. Sealing is canonical serialization, never evidence of I/O.
 * FILES = SHA256("LNN4FIL1" || LE32(9) || each LE32(strlen(name), bytes)
 * || name without NUL || full padded-file SHA256), in the order returned by
 * file_name. The RAM seal also binds mapper and FAT mount epochs, proposal,
 * provisional mount nonce and initializer build. No host importer exists. */
const char *ln_n58_relocation_file_name(unsigned index);
bool ln_n58_relocation_files_seal(struct ln_n58_relocation_files *files);

struct ln_n58_relocation_inputs {
    uint32_t epoch,mount_epoch;
    const struct ln_n58_recovery_root *root;
    const struct ln_n58_recovery_installation *installation;
    const struct ln_n58_recovery_capture *capture;
    const struct ln_n58_recovery_reference *reference;
    const struct ln_n58_recovery_pins *pins;
    const uint8_t *map,*placement,*admission,*parameters,*initializer_build_id,*chip_ids;
    const uint8_t (*boot_sha256)[32];
};
enum ln_n58_relocation_phase {
    LN_N58_RELOCATION_OFF,LN_N58_RELOCATION_RECOVERY,LN_N58_RELOCATION_SELECTED,LN_N58_RELOCATION_RINGS,LN_N58_RELOCATION_SEED,
    LN_N58_RELOCATION_SPARE,LN_N58_RELOCATION_LOGICAL,LN_N58_RELOCATION_DRAFT,
    LN_N58_RELOCATION_COMPLETE,LN_N58_RELOCATION_FAILED
};
struct ln_n58_relocation_work {
    _Alignas(8) struct ln_n58_relocation_inputs in;
    struct ln_n58_initial_witness draft;
    struct ln_n58_vfl_sequence_source selected[4];
    struct ln_n58_vfl_retirement_sequence sequence;
    struct ln_n58_recovery_pins rebuilt;
    struct ln_sha256 census,spare,source,logical,recovery;
    uint8_t raw[4352],projection[4096],group_hash[32],census_sha256[32],initial_input_sha256[32];
    uint8_t zero_hash[4][32],ring_sha256[64][32],draft_sha256[32];
    uint32_t counters[64],phase,index,epoch,reads,error,last_status,closing_usn,maximum;
    uint32_t selected_rows,group_blank,seed_row,groups;
    bool unsafe_latched;
};
struct ln_n58_relocation_result {
    struct ln_n58_initial_witness witness;
    struct ln_n58_vfl_prepared successor;
    uint32_t epoch,reads,maximum;
    uint8_t census_sha256[32];
};
/* Private native read-only preparation. Zero work once. The native caller
 * exclusively retains all disjoint inputs through finish, freezes FAT/MSC
 * and mutation, and rechecks the live FAT mount epoch itself. Each poll
 * audits one physical page pair or one winning LPN with physical provenance.
 * DRAFT omits FILES and INITIALIZER and cannot encode a valid witness.
 * No phase grants a program/erase lease or consumes an intent. */
bool ln_n58_volume_relocation_begin(struct ln_n58_relocation_work *work,const struct ln_n58_relocation_inputs *in);
bool ln_n58_volume_relocation_poll(struct ln_n58_relocation_work *work);
bool ln_n58_volume_relocation_finish(struct ln_n58_relocation_work *work,
    const struct ln_n58_relocation_files *files,struct ln_n58_relocation_result *result);
/* A failed uncertain read retains the exclusive owner even when DMA later
 * appears idle. Neither a mapper reset nor return to another image can release
 * that owner. This is a terminal gate, not a recovery or retry command. */
bool ln_n58_volume_relocation_return_ready(void);
#endif
