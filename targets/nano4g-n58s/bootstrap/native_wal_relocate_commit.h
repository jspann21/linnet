#ifndef LINNET_N58_NATIVE_WAL_RELOCATE_COMMIT_H
#define LINNET_N58_NATIVE_WAL_RELOCATE_COMMIT_H
#include "native_wal_relocate_stage.h"
#include "native_wal_io.h"
#include "native_wal_files.h"
struct ln_n58_relocate_commit {
    const struct ln_n58_relocate_stage *stage;
    const struct ln_fat32 *fresh_fat;
    struct ln_n58_wal_io *io;
    struct ln_n58_wal_mutate mutation;
    struct ln_n58_wal_mutate_work work;
    struct ln_sha256 hash;
    uint8_t stage_sha256[32],fat_sha256[32];
    uint32_t epoch,phase,index,pages;
    int error;
    bool started,active,complete,pending,unsafe_latched,writer_retired;
    _Alignas(32) uint8_t readback[4096];
};
/* Exclusive internal owner only. FIRST retire the payload writer, perform full
 * independent namespace recovery and obtain a NEW native lease. Remount and
 * prove the actual canonical system-file set through that new owner. Admit
 * the complete later map/Root publication budget before beginning any repair.
 * This constructor checks a fresh unused current IO owner, newer epoch,
 * unchanged immutable R and FAT geometry/file proof. It supplies no exclusive
 * physical ownership, Root budget or map-replacement authority itself.
 *
 * Independently hash the staged R again through the fresh owner and compare
 * every complete metadata before-image before accepting one sparse commit.
 * On acceptance the ordinary IO owner is retired (opened=false), with no
 * generic contiguous adoption. Finish the accepted transaction through all3
 * pristine HEADs and idle, then independently recover the whole namespace.
 * FIRST valid HEAD can select the complete new FAT on a cold cut. Complete
 * here means those publication barriers, never a new media view or host ACK.
 * No map/Root/pin change, recovery shortcut, USB command or caller is supplied.
 * Retain all state/buffers; uncertain completion remains quarantined. */
bool ln_n58_relocate_commit_begin(struct ln_n58_relocate_commit *,
    const struct ln_n58_relocate_stage *,const struct ln_n58_wal_files *fresh_files,struct ln_n58_wal_io *);
void ln_n58_relocate_commit_poll(struct ln_n58_relocate_commit *,uint32_t now);
#endif
