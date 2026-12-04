#ifndef LINNET_N58_NATIVE_WAL_BOOT_H
#define LINNET_N58_NATIVE_WAL_BOOT_H
#include "native_wal_files.h"
#include "recovery_boot.h"
enum ln_n58_wal_boot_phase {LN_N58_BOOT_OFF,LN_N58_BOOT_OPEN,LN_N58_BOOT_READ,
    LN_N58_BOOT_READY,LN_N58_BOOT_DRAIN,LN_N58_BOOT_FAILED};
struct ln_n58_wal_boot_work {
    struct ln_n58_recovery_boot_work boot;
    _Alignas(32) uint8_t source_root[4096],desired_root[4096];
};
struct ln_n58_wal_boot {
    struct ln_n58_wal_files *files;
    struct ln_n58_wal_boot_work *work;
    uint8_t *image;
    uint8_t root_sha256[32],image_sha256[32];
    uint32_t capacity,phase,error,deadline,generation,slot,valid_slots,bytes,offset,chunk,epoch;
    bool started,active,pending,opened,selected,complete,canceled,retired,native_abi;
};
/* Read both Root-bound slot extents through the already admitted native FAT
 * owner and its complete protected set proof. Derive valid_slots from actual
 * full image readback/hash/target/profile/address validation, then apply shared
 * Boot selection and independently reread the selected image. File allocation
 * capacity never extends the authenticated image extent. I/O/chain failures
 * stop; deterministic invalid image contents alone permit another valid slot.
 *
 * READY prepares an ATTEMPT Root only. It grants no Root publication, image
 * execution, OS healthy ACK or installation. Native publication must re-inventory
 * its exact source and all3 barriers, and independently recover the result.
 * Caller drives backend polling. Exclusive files/image/work stay retained until
 * retirement; cancel/error drains before FAT abandon. ZERO once at reset. */
bool ln_n58_wal_boot_begin(struct ln_n58_wal_boot *,struct ln_n58_wal_files *,
    uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout_us,struct ln_n58_wal_boot_work *);
/* Standalone native Boot additionally excludes every image without the exact
 * Root-aware OS ABI before selecting or preparing an ATTEMPT. */
bool ln_n58_wal_boot_begin_native(struct ln_n58_wal_boot *,struct ln_n58_wal_files *,
    uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout_us,struct ln_n58_wal_boot_work *);
void ln_n58_wal_boot_poll(struct ln_n58_wal_boot *,uint32_t now);
void ln_n58_wal_boot_cancel(struct ln_n58_wal_boot *);
bool ln_n58_wal_boot_prepared(struct ln_n58_wal_boot *);
bool ln_n58_wal_boot_retire(struct ln_n58_wal_boot *);
#endif
