#ifndef LINNET_N58_VOLUME_BOOT_H
#define LINNET_N58_VOLUME_BOOT_H
#include <stdbool.h>
#include <stdint.h>
/* Narrow foreground access through the current mapper's existing DMA scratch.
 * No new DMA allocation. Complete original mapper audits and a live epoch are
 * required. This interface cannot access any block except physical boot zero.
 * Admission and reads confer no program or erase permission. */
bool ln_n58_volume_boot_admit(uint32_t epoch,uint8_t ids[64]);
bool ln_n58_volume_boot_read(uint32_t epoch,unsigned ce,unsigned page,uint8_t out[4352]);
bool ln_n58_volume_boot_transfer(uint32_t epoch);
/* Separately compiled development publication owner. Caller must have freshly
 * authenticated the entire primary/Apple blocks and scanned BOTH target boot
 * domains in this epoch. Exactly two nonprimary CEs may be armed. Never erase.
 * Record input is existing canonical STAT512, not an arbitrary physical page.
 * Every append requires a full blank target and complete physical readback. */
bool ln_n58_volume_boot_arm(uint32_t epoch,unsigned mask,const void *owner);
uint32_t ln_n58_volume_boot_program(uint32_t epoch,const void *owner,unsigned ce,
    unsigned page,const uint8_t record[512]);
bool ln_n58_volume_boot_idle(uint32_t epoch,const void *owner);
bool ln_n58_volume_boot_unsafe(void);
/* Explicit development interruption experiment only: consume once after NAND
 * program-confirm and reset before status/readback/ACK. USB power may let NAND
 * finish; this must never be described as a power-loss/torn-page proof. */
bool ln_n58_volume_boot_interrupt(uint32_t epoch,const void *owner);
/* Separate initial Root4 owner only. Exactly one prepared tail row per
 * secondary CE, exact native-generated canonical Root digest; never erase,
 * retry, primary access, settings mutation or general media authority. */
bool ln_n58_volume_root_arm(uint32_t epoch,const void *owner,unsigned first_tail_page,const uint8_t digest[32]);
uint32_t ln_n58_volume_root_program(uint32_t epoch,const void *owner,unsigned ce,
    unsigned page,const uint8_t frame[1536]);
struct ln_n58_recovery_root_scan;
/* Cold interrupted-CLOSED repair only. The native recovery owner first reads
 * exact installed R through freshly audited legacy FAT, then freshly scans all
 * four complete boot blocks/prefixes. Arm independently checks fresh factory,
 * VFL, full free-pool and control evidence against the selected stable CLOSED
 * Root and all12 READID bytes. It freezes the exact canonical existing Root.
 * Only missing pristine members get one append, never semantic mutation or
 * erase. A torn append consumes its row; reset/re-admission is required after
 * failure. Release requires a newer complete all3-pristine same-digest scan
 * plus idle. Existing verified copies are preserved. No host Root bytes or
 * USB caller, no INITIAL/ACTIVE close grant and no ordinary installation. */
bool ln_n58_volume_closed_repair_arm(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *head);
struct ln_n58_recovery_installation;
/* After a fresh legacy FAT read and a current pristine DRAIN inventory, arm
 * one CLOSED append per member. Revalidate the exact R bytes, stock controller
 * checkpoint, VFL retirement and complete free list before any append. */
bool ln_n58_volume_drain_close_arm(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *head,
    const uint8_t *context,const struct ln_n58_recovery_installation *,const uint8_t *image,
    unsigned image_bytes,uint8_t digest[32]);
uint32_t ln_n58_volume_closed_repair_program(uint32_t epoch,const void *owner,unsigned member);
bool ln_n58_volume_closed_repair_release(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *head);
/* Separate INITIAL same-digest repair after original-state reconstruction.
 * This uses the exact retained native INITIAL audit rather than pretending
 * its private pool is freshly blank/free. The recovery owner independently
 * rechecks R, all prefixes and all3 map/INIT. No HEAD/DATA commit, ACTIVE replay,
 * metadata erase, semantic Root transition or Apple entry is granted. */
bool ln_n58_volume_initial_root_repair_arm(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *head);
uint32_t ln_n58_volume_initial_root_repair_program(uint32_t epoch,const void *owner,unsigned member);
bool ln_n58_volume_initial_root_repair_release(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *head);
struct ln_n58_apple_restore;
struct ln_n58_apple_restore_work;
struct ln_n58_recovery_region;
/* Separate stock restoration lifetime, available only in paired Recovery.
 * Requires this runtime's completed, released native CLOSED publication and
 * fresh stock checkpoint/INS2/R. Native phase-bound callbacks alone may restore
 * canonical Apple blocks; existing Root/settings/raw APIs retain their fences.
 * Uses the retired codec workspace and authenticated-prefix CPU reservation. */
bool ln_n58_volume_apple_restore_begin(uint32_t epoch,struct ln_n58_apple_restore *,
    struct ln_n58_apple_restore_work *,const struct ln_n58_recovery_region *,
    const struct ln_n58_recovery_installation *,const uint8_t *recovery,unsigned recovery_bytes,
    uint8_t *prefix,unsigned prefix_capacity,uint32_t now,uint32_t timeout_us);
#endif
