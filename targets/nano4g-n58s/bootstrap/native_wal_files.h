#ifndef LINNET_N58_NATIVE_WAL_FILES_H
#define LINNET_N58_NATIVE_WAL_FILES_H
#include "native_wal_fat.h"
#define LN_N58_SYSTEM_FILES 17u
bool ln_n58_wal_partition_range(const uint8_t mbr[512],unsigned scale,uint64_t sectors,
    uint64_t *first,uint64_t *count);
enum ln_n58_wal_files_phase {LN_N58_FILES_OFF,LN_N58_FILES_MOUNT,LN_N58_FILES_OPEN,
    LN_N58_FILES_PROOF,LN_N58_FILES_SELECT,LN_N58_FILES_READY,LN_N58_FILES_DRAIN,LN_N58_FILES_FAILED};
struct ln_n58_wal_files {
    struct ln_n58_wal_fat *adapter;
    struct ln_fat32_config config;
    struct ln_fat32 fat;
    struct ln_fat32_file file[LN_N58_SYSTEM_FILES],proof[LN_N58_SYSTEM_FILES];
    uint8_t root_sha256[32],mbr[512];
    uint32_t phase,generation,deadline,found,index,scale,selected;
    int error;
    bool started,pending,active,complete,canceled;
};
/* Native system-file discovery, not an installation or close grant. Mount the
 * actual MEDIA view: direct FAT32 first, otherwise one bounded nonoverlapping
 * MBR FAT candidate with 512/1024/2048/4096-byte partition units. Only BPB FORMAT
 * rejection tries another scale; I/O/corruption never falls back. The shared
 * library independently normalizes BPB sector size and validates both FATs.
 *
 * Discover the Root-authoritative native file set (Boot state is in Root, not
 * BOOT0/BOOT1 files), require both preallocated slots and exact R file extent,
 * and prove all discovered file/directory chains together before READY. This
 * does not verify R contents or replace its independent installed map/pins.
 * READY also does not establish all normal OS stores or image validity.
 * select_slot reopens its exact canonical path under the retained proof so
 * the update owner can admit that inactive target without a host file handle.
 *
 * Config comes directly from the same private native adapter. Caller drives
 * its backend and this poller; one poll makes at most one FAT callback/poll.
 * Exclusively retain state/config/native inputs; no external media owner may
 * change them. Cancel/error drains before FAT abandon, with no I/O retry.
 * ZERO once at reset. No ordinary OS/USB caller or hardware qualification. */
bool ln_n58_wal_files_begin(struct ln_n58_wal_files *files,struct ln_n58_wal_fat *adapter,
    const struct ln_fat32_config *config,uint32_t now,uint32_t timeout_us);
void ln_n58_wal_files_poll(struct ln_n58_wal_files *files,uint32_t now);
bool ln_n58_wal_files_select_slot(struct ln_n58_wal_files *files,unsigned slot,
    uint32_t now,uint32_t timeout_us);
void ln_n58_wal_files_cancel(struct ln_n58_wal_files *files);
#endif
