#ifndef LINNET_N58_NATIVE_WAL_FAT_H
#define LINNET_N58_NATIVE_WAL_FAT_H
#include "native_wal_io.h"
#include "services/storage/fat32.h"
struct ln_n58_wal_fat_backend {
    /* Native-owned controller service:0 while recovering/rotating,1 ready,
     *2 failed. rotate accepts only a retired block-request boundary. */
    unsigned (*state)(void *context);
    bool (*rotate)(void *context);
    void *context;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    /* Reserve the entire pending write before the new lease is reported ready. */
    bool (*rotate_pages)(void *context,unsigned pages);
#endif
};
struct ln_n58_wal_fat {
    struct ln_n58_wal_io *io;
    struct ln_n58_wal_fat_backend backend;
    uint8_t root_sha256[32],*buffer,*bulk_staging;
    uint64_t sector,disk_sectors;
    uint32_t op,sectors,completed,chunk,generation,max_read,timeout,rotation_epoch;
    bool bound,pending,issued,writable,poisoned,waiting_rotation;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    uint32_t bulk_bytes;
#endif
    _Alignas(32) uint8_t staging[4096];
};
/* Private native FAT32 adapter, not a mount/write/installation grant. Caller
 * FIRST admits a current ACTIVE block owner, exact logical media bounds and
 * exclusive ownership of this FAT context. The existing FAT library still
 * validates BPB/partition/chain/set proofs before a filesystem write. Exports
 * only the Root's MEDIA-relative512-byte space; never firmware/FTL partitions.
 *
 * Identical callback polls retire the SAME request. At most8 sectors per
 * underlying transfer; larger bounded FAT reads split without reissuing an
 * accepted transfer. Writes are copied into retained CPU staging, and reads
 * reach their caller only after a verified complete chunk. Changed callback
 * arguments poison the adapter and cancel/drain its existing block operation.
 * No failed or uncertain operation is retried. Insufficient lease space before
 * acceptance may request the separate native rotation owner, then wait for
 * its full recovery/barriers. Root identity must remain exact across rotation.
 *
 * The caller drives the native backend AND FAT polling. After cancellation or
 * an I/O error, call drain until it retires the old block buffer before FAT
 * abandon or adapter reuse. Underlying quarantined IO/work stays retained by
 * its own owner until reset. No ordinary ATA/USB caller or hardware qualification.
 * ZERO once at reset; all adapter/config/caller buffers remain exclusive and
 * disjoint from block-source/transaction objects. */
bool ln_n58_wal_fat_bind(struct ln_n58_wal_fat *adapter,struct ln_n58_wal_io *io,
    const struct ln_n58_wal_fat_backend *backend,bool writable,unsigned max_read_sectors,
    uint32_t timeout_us,struct ln_fat32_config *config);
bool ln_n58_wal_fat_drain(struct ln_n58_wal_fat *adapter);
/* Optional disjoint32KiB retained CPU workspace for complete aligned writes.
 * The native OS updater can bind its own 16KiB workspace instead.
 * Configuration requires a current idle owner; ordinary bindings retain8-sector
 * chunks. The existing adapter owns cancellation, poison drain and rotation. */
bool ln_n58_wal_fat_write_workspace(struct ln_n58_wal_fat *,uint8_t *workspace,unsigned bytes);
#endif
