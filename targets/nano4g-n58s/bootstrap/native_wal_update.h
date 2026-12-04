#ifndef LINNET_N58_NATIVE_WAL_UPDATE_H
#define LINNET_N58_NATIVE_WAL_UPDATE_H
#include "native_wal_fat.h"
#include "recovery_boot.h"
#include "boot/include/sha256.h"
enum ln_n58_wal_update_phase {
    LN_N58_UPDATE_OFF,LN_N58_UPDATE_WRITE,LN_N58_UPDATE_READ,
    LN_N58_UPDATE_FLUSH,LN_N58_UPDATE_PREPARED,LN_N58_UPDATE_DRAIN,LN_N58_UPDATE_FAILED
};
struct ln_n58_wal_update_work {
    struct ln_n58_recovery_boot_work boot;
    struct ln_sha256 hash;
    _Alignas(32) uint8_t readback[4096],source_root[4096],desired_root[4096];
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    _Alignas(32) uint8_t staging[16384];
#endif
};
struct ln_n58_wal_update {
    struct ln_n58_wal_fat *adapter;
    struct ln_fat32 *fat;
    struct ln_n58_wal_update_work *work;
    struct ln_fat32_file file;
    const uint8_t *image;
    void (*progress)(void *context);
    void *progress_context;
    uint8_t root_sha256[32],image_sha256[32];
    uint32_t phase,error,generation,epoch,slot,bytes,offset,chunk,deadline;
    bool started,active,pending,complete,canceled,retired;
};
/* Private inactive-slot staging over an already prepared native FAT context.
 * Caller FIRST discovers the actual partition, opens the exact OS0.LOS or
 * OS1.LOS target last, and validates the complete protected-file/directory set
 * (including both slots and immutable R). The FAT context remains exclusive;
 * no other reader, writer, mount, open or host owner may use it until retirement.
 * Its adapter must be this same admitted ACTIVE Root's private native backend.
 * This owner supplies neither filesystem discovery nor that ownership proof.
 *
 * Full release LNOS validation and inactive-slot Boot admission precede I/O.
 * A preallocated slot can exceed the image extent. Write/flush precede complete
 * independent file readback, SHA comparison and another actual idle barrier.
 * Only then is the exact next Root OFFER prepared. PREPARED is NOT persistent
 * Root publication, boot/health acknowledgement, execution or installation.
 * Native startup must read the Root-bound image extent, not unused slot capacity.
 *
 * Caller drives native recovery/backend polling; one update poll invokes at
 * most one FAT poll. No failed write is replayed. Cancel/deadline/error drains
 * the adapter before abandoning FAT; source/DMA quarantine remains retained by
 * its native owner. ZERO state once at reset. Image, FAT, adapter, state/work
 * and every underlying native view remain exclusively retained and disjoint.
 * No ordinary OS/USB caller or physical update qualification is provided. */
bool ln_n58_wal_update_begin(struct ln_n58_wal_update *update,
    struct ln_n58_wal_fat *adapter,struct ln_fat32 *fat,unsigned slot,
    const uint8_t *image,unsigned bytes,uint32_t now,uint32_t timeout_us,
    struct ln_n58_wal_update_work *work);
/* Identical integrity/ownership checks, with progress service during complete
 * image CRC/SHA passes. Callback may service transport only; never reenter
 * recovery/FAT, change input bytes or admit another media owner. */
bool ln_n58_wal_update_begin_progress(struct ln_n58_wal_update *update,
    struct ln_n58_wal_fat *adapter,struct ln_fat32 *fat,unsigned slot,
    const uint8_t *image,unsigned bytes,uint32_t now,uint32_t timeout_us,
    struct ln_n58_wal_update_work *work,void (*progress)(void *context),void *context);
void ln_n58_wal_update_poll(struct ln_n58_wal_update *update,uint32_t now);
void ln_n58_wal_update_cancel(struct ln_n58_wal_update *update);
/* CPU integrity/retained-owner check only. The native Root publisher must
 * separately recover the current namespace, freeze/unbind the media owner and
 * require this exact expected Root before publishing. No host receipt is proof. */
bool ln_n58_wal_update_prepared(struct ln_n58_wal_update *update);
/* Freeze a prepared staging result before the separate native Root owner
 * unbinds/re-recovers its source. Drain first, then abandon this exclusive FAT
 * context. Retained source image/work remain immutable through publication;
 * the publisher must independently match the freshly recovered expected Root.
 * This never publishes a Root or releases native source/quarantine buffers. */
bool ln_n58_wal_update_retire(struct ln_n58_wal_update *update);
#endif
