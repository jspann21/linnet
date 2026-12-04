#ifndef LINNET_N58_RECOVERY_FILE_H
#define LINNET_N58_RECOVERY_FILE_H
#include "recovery_capture.h"
#include "services/storage/fat32.h"
enum ln_n58_recovery_file_phase {
    LN_N58_RFILE_OFF,LN_N58_RFILE_MOUNT,LN_N58_RFILE_OPEN,
    LN_N58_RFILE_READ,LN_N58_RFILE_READY,LN_N58_RFILE_FAILED
};
struct ln_n58_recovery_file {
    struct ln_fat32 fat;
    struct ln_fat32_file file;
    struct ln_n58_recovery_capture capture;
    struct ln_n58_recovery_installation installation;
    struct ln_image_info image;
    uint8_t *table;
    uint64_t media_first,media_end;
    uint32_t phase,error,offset,chunk,table_bytes;
    bool pending,data_seen,active,unsafe_latched;
};
/* CLOSED-only native file-data integration. Caller independently discovers the
 * nested FAT partition in INTERNAL512 units and freezes the live mapper/FS/USB
 * owners. This owner mounts it afresh read-only and requires a clean/error-free
 * FAT header, opens /.LINNET/RECOVERY.LOS, and stages only exact installed R.
 * Partition bounds must lie in Root's discovered media view; this interface
 * does not infer geometry from a unit, trust a saved host map or admit a region.
 * No existing FS context is reused. ZERO once after reset. All buffers are owned
 * until READY/FAILED. Table capacity is the canonical maximum12420 bytes;
 * slices capacity1..1024. Staging is the existing08800000 reservation.
 * This performs read-only native I/O only when explicitly called by a future
 * admitted owner. It is not linked to installed startup or a USB command. */
bool ln_n58_recovery_file_begin(struct ln_n58_recovery_file *file,
    const struct ln_n58_recovery_root_scan *head,
    const struct ln_n58_recovery_installation *installation,const uint8_t nonce[32],
    uint64_t partition,uint64_t sectors,struct ln_n58_recovery_slice *slices,
    unsigned capacity,uint8_t table[LN_N58_RECOVERY_MAP_MAX]);
/* Initial read-only observer only. Its exclusive owner must first prove all
 * Root tails absent, original native ADM1 and the canonical unpublished proposal.
 * Mount and file authentication are identical to the CLOSED path, but this
 * capture is marked provisional and is unusable by pool/namespace admission.
 * The observation nonce is not an OPEN nonce or a durable write attempt fence. */
bool ln_n58_recovery_file_proposal_begin(struct ln_n58_recovery_file *file,
    const struct ln_n58_recovery_root *proposal,
    const struct ln_n58_recovery_installation *installation,const uint8_t nonce[32],
    uint32_t epoch,uint64_t partition,uint64_t sectors,struct ln_n58_recovery_slice *slices,
    unsigned capacity,uint8_t table[LN_N58_RECOVERY_MAP_MAX]);
/* At most one FAT I/O callback per poll. Metadata never enters the R map.
 * Only completed R data-sector reads contribute their actual cache provenance.
 * Final image SHA/header/CRC/entry and independent capture SHA must both pass.
 * READY means verified host-independent preparation only, not pins/publication,
 * image execution, persistent recovery or write/Apple/normal-OS admission. */
void ln_n58_recovery_file_poll(struct ln_n58_recovery_file *file);
#endif
