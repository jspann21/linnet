#ifndef LINNET_S5L8720_RECOVERY_H
#define LINNET_S5L8720_RECOVERY_H
#include <stdint.h>
#include <stdbool.h>
/* Native integration only after the private physical capture ledger completes.
 * Publishes and independently re-inventories all3 MAP/INIT/OPEN, then hands the
 * mapper to fresh recovery/INITIAL-first-lease discovery without a USB reset.
 * No USB caller, ACTIVE Root, DATA admission or consumer installation grant. */
bool ln_n58_recovery_open(void);
/* Native first-lease activation, or same-head ACTIVE Root mirror repair after
 * full namespace/DATA recovery and pristine all3 BASE/lease/highest HEAD proof.
 * Repair preserves every Boot/media/semantic field. No USB caller, original
 * media replay, image/health ACK or DATA grant. */
bool ln_n58_recovery_activate(void);
/* Integrated recovery-only Boot candidate. No ordinary filesystem/OS startup
 * precedes selected Root/INIT recovery. Ordinary installation stays disabled.
 * The additional RECOVERY_WRITE_CANDIDATE profile bootstraps INITIAL metadata
 * leases after original-state audit, then independently recovers them. Its
 * native close integration is separate from the read-only USB rollback audit;
 * no USB close caller or ordinary installation is enabled. A separate native
 * ACTIVE block-request candidate is declared below; it is not an OS ACK or
 * ordinary storage capability. */
_Noreturn void ln_n58_recovery_main(void);
void ln_n58_recovery_diagnostics(uint32_t out[14]);
/* First error46 media phase/substate; CPU-only, no storage authority. */
void ln_n58_recovery_media_failure(uint32_t out[14]);
/* Read-only RAM maintainer: nine64-byte slices of one frozen namespace report.
 * No physical read, repair, publication or persistent authority is granted. */
bool ln_n58_recovery_maintenance_observe(unsigned page,uint8_t out[64]);
bool ln_n58_recovery_maintenance_read(unsigned artifact,uint32_t offset,unsigned bytes,uint8_t out[64]);
bool ln_n58_recovery_maintenance_media(uint32_t selector,uint8_t out[64]);
bool ln_n58_recovery_maintenance_control(uint8_t out[64]);
bool ln_n58_recovery_maintenance_retirement(uint8_t out[64]);
/* Read-only capability extension, distinct from installation authority. */
void ln_n58_recovery_capabilities(uint32_t out[14]);
/* Dedicated recovery connection, distinct from an executing OS/HEALTHY claim.
 * Read-only live Root/INS2 observation; no staging or persistent write grant. */
bool ln_n58_recovery_link_observe(uint8_t out[256]);
/* Dedicated one-shot recovery update. Claim consumes a fresh native media
 * lease after exact current Root comparison. Only this owner may stage an OS;
 * the native owner selects the nonconfirmed slot. Completion is a recovered
 * OFFER, never OS startup health. New connection resets cannot replay it. */
/* Volatile selection only. Stops automatic slot entry before it starts; no
 * Root, storage lease, image staging or persistent write is admitted. */
bool ln_n58_recovery_link_select(void);
bool ln_n58_recovery_link_claim(const uint8_t root_sha256[32]);
bool ln_n58_recovery_link_stage_allowed(void);
bool ln_n58_recovery_link_install(const uint8_t *image,unsigned bytes,
    const uint8_t root_sha256[32],const uint8_t image_sha256[32]);
unsigned ln_n58_recovery_link_state(void);
bool ln_n58_recovery_link_job_observe(uint8_t out[512]);
bool ln_n58_recovery_link_restart_ready(void);
bool ln_n58_recovery_link_quiesce(void);
/* Paired Recovery only: one installation/Root/build/nonce-bound request to
 * materialize the current media through the existing DRAIN controller and
 * independently verify CLOSED ownership. Holds Recovery at that boundary;
 * does not restore boot blocks, enter Apple, or admit a second request. */
bool ln_n58_recovery_apple_storage_begin(const uint8_t request[160]);
bool ln_n58_recovery_apple_storage_observe(uint8_t out[512]);
bool ln_n58_recovery_apple_storage_fault(const uint8_t request[160],uint8_t out[512]);
/* Separate one-shot Apple boot restoration after that exact CLOSED job.
 * Four canonical Apple blocks are independently verified before restart is
 * exposed. Native file cleanup and an observed Apple boot remain host work. */
bool ln_n58_recovery_apple_restore_begin(const uint8_t request[160]);
bool ln_n58_recovery_apple_restore_observe(uint8_t out[512]);
/* Root-aware OS service, compiled only into the explicit native storage
 * candidate. Requires the early executing-image proof, then freshly discovers
 * the SAME ATTEMPT Root and independently reads exact mapped recovery R.
 * No legacy fallback. Poll obtains a new native lease before ready; callers
 * retain normal block-request ownership and must never reset this service. */
bool ln_n58_recovery_os_begin(void);
void ln_n58_recovery_os_poll(void);
/* 0 recovering, 1 native media ready, 2 terminal failure. Capacity is the
 * authenticated MEDIA window in internal 512-byte sectors, not retail size. */
unsigned ln_n58_recovery_os_state(uint64_t *sectors);
/* After the ordinary block queue has flushed/frozen, retire the idle adapter
 * and release its controller/source lifetime. Failure retains all owners. */
bool ln_n58_recovery_os_quiesce(void);
void ln_n58_recovery_os_enter_paired(void);
/* The normal OS alone derives readiness from its live executive, first frame,
 * mounted/proved files, idle codec/DMA and actual memory policy. No host flags.
 * Candidate confirmation publishes/re-inventories all3 physical Root copies. */
bool ln_n58_recovery_os_confirm(void);
/* One native update lifetime after the ordinary filesystem/block queue has
 * been flushed and frozen. The caller must retain the complete staged image.
 * Expected Root prevents a stale Windows selection from starting publication;
 * slot selection, full native ABI validation and OFFER derive on device.
 * State:0 absent,1 running,2 independently recovered OFFER,3 terminal failure.
 * Completion still requires restart, ATTEMPT and a new OS-derived HEALTHY. */
bool ln_n58_recovery_os_update_allowed(const uint8_t *image,unsigned bytes,const uint8_t root_sha256[32]);
bool ln_n58_recovery_os_update_begin(const uint8_t *image,unsigned bytes,const uint8_t root_sha256[32]);
unsigned ln_n58_recovery_os_update_state(void);
void ln_n58_recovery_os_update_snapshot(uint32_t words[16]);
bool ln_n58_recovery_os_confirmed(void);
/* Confirmed current Root only: one READ poll while an immutable LCD snapshot
 * drains. No write/erase/background mutation. False leaves the ATA owner held. */
bool ln_n58_recovery_os_display_read(uint32_t now);
void ln_n58_recovery_os_display_read_observe(uint8_t out[64],uint32_t usb_generation);
/* Exclusive canonical recovery-file repair, using only the running OS and
 * normal native WAL/Root interfaces. Prepare retains the unchanged file through plan state2;
 * continue binds the exact device plan digest. State4 requires normal restart.
 * Retain all workspace after any failure; no automatic operation replay. */
bool ln_n58_recovery_os_relocation_allowed(const uint8_t request[72]);
bool ln_n58_recovery_os_relocation_begin(const uint8_t request[72]);
bool ln_n58_recovery_os_relocation_continue(const uint8_t nonce[32],const uint8_t plan[32]);
unsigned ln_n58_recovery_os_relocation_state(void);
bool ln_n58_recovery_os_relocation_observe(uint8_t out[512]);
/* Confirmed exclusive MEDIA entry: installation identity and captured USB units. */
bool ln_n58_recovery_os_disk_identity(char serial[17],uint32_t *sector_bytes);
unsigned ln_n58_recovery_os_filesystem_generation(void);
unsigned ln_n58_recovery_os_recovery_bytes(void);
struct ln_fat32_config;
bool ln_n58_recovery_os_filesystem_config(struct ln_fat32_config *config);
/* Read-only Link observation. Contains live Root/Boot identities and readiness,
 * not host admission, a mutation receipt or hardware qualification. */
bool ln_n58_recovery_os_observe(uint8_t out[416]);
/* CPU-only identity-bound description of the currently verified metadata
 * lease and excluded domains. No raw page, physical read or write authority. */
bool ln_n58_recovery_os_lease_observe(uint8_t out[640]);
/* Read-only MEDIA window status. Page-commit budgets include neither a new
 * write grant nor a promise about payload bytes. Valid budgets require the
 * current all3 Root/media owner and an idle accepted-request boundary. */
bool ln_n58_recovery_os_media_observe(uint8_t out[256]);
/* Typed, read-only installed R provenance. Uses existing startup read evidence;
 * bounded 18-slice pages, current Root/BASE/lease binding, no NAND command. */
bool ln_n58_recovery_os_map_observe(unsigned first,uint8_t out[1024]);
/* Exclusive MSC owner only: accept one identity/nonce-bound asynchronous
 * maintenance window. No host transfer remains pending while it runs. */
bool ln_n58_recovery_os_media_begin(const uint8_t request[256]);
bool ln_n58_recovery_os_read_fault_reset_ready(void);
/* Terminal C1 cleanup failure only, after retained evidence and completed
 * all3 publication/erase/FF/idle barriers. No mutation replay or FLUSH ACK. */
bool ln_n58_recovery_os_media_fault_reset_ready(void);
bool ln_n58_recovery_os_base_fault_idle(const uint8_t *delivered);
/* Fixed retained PREFIX fault views only, no general RAM/NAND window. */
bool ln_n58_recovery_os_reclaim_fault_export(unsigned chunk,uint8_t out[4096]);
bool ln_n58_recovery_os_reclaim_fault_restart(const uint8_t request[256]);
bool ln_n58_recovery_os_media_busy(void);
/* First ATA or native updater I/O failure retained in uncached RAM, diagnostic only. */
void ln_n58_recovery_os_io_fault(unsigned status,int callback_status,unsigned op,unsigned sectors);
/* Queue a read-only INITIAL rollback audit from a fully recovered first lease.
 * This does not erase the pool, close Root or grant return to Apple. The actual
 * legacy mapper, FAT reader and complete installed recovery image are checked
 * by foreground polling. No host-provided admission or mapping is accepted. */
bool ln_n58_recovery_rollback_audit(void);
/* Read-only CLOSED preparation. Capture exact installed R through fresh native
 * FAT/provenance, construct whole-R deny pins and an original-audit-bound INIT
 * proposal, then double-read the physical mapped R and validate its exact image
 * and unchanged native evidence. No map/context/OPEN publication, raw writer or
 * lease is granted. */
bool ln_n58_recovery_capture(void);
bool ln_n58_recovery_return_ready(void);
/* Native INITIAL-close integration only; no USB caller/installation gate.
 * Includes original audit, metadata-pool dissolution, strict full-pool audit,
 * exact FAT/R readback, next CLOSED publication and fresh all3 inventory. Cold
 * interrupted-close repair and physical qualification remain required. */
bool ln_n58_recovery_initial_close(void);
struct ln_n58_wal_io_result;
/* Native ACTIVE media integration, still private and unqualified on hardware.
 * Prepare admits the recovered mount/controller and publishes a NEW all3 lease
 * asynchronously; no request is accepted until that barrier finishes. The
 * block owner then supplies READ/WRITE/FLUSH operations1/2/3, at most8 internal
 *512-byte sectors. Buffers remain retained until take; errors carry exact
 * durable sector counts and source fencing. Cancel drains an already-begun
 * page transaction before retiring its result. No USB or ordinary ATA caller,
 * ACTIVE close/Apple handoff or installation gate is supplied. */
bool ln_n58_recovery_media_prepare(void);
/* At a retired request boundary, recover the full namespace with a higher
 * source epoch and publish a NEW lease. Its pristine all3 prefix barrier
 * precedes reclamation of superseded metadata and zero-membership DATA units.
 * Reclaimed DATA append bounds require a second full recovery/new lease before
 * reuse. No live/retired/unreadable data or Root/R pin is erased.
 * A fragmented full DATA unit may first evacuate its live pages into the whole
 * reserve, with all3 HEAD+idle before fresh recovery and victim reclamation.
 * This does not supply legacy-baseline merge or general capacity/close qualification. */
bool ln_n58_recovery_media_rotate(void);
bool ln_n58_recovery_media_start(unsigned op,uint64_t sector,unsigned sectors,uint8_t *buffer,
    uint32_t now,uint32_t timeout_us);
unsigned ln_n58_recovery_media_write_pages(void);
struct ln_fat32_config;
struct ln_fat32;
/* The existing FAT32 layer can bind to this private ACTIVE block owner. Its
 * normal partition/chain/set proofs remain mandatory; true is not consumer
 * write admission. Native callbacks wait through a pre-acceptance lease
 * rotation, preserve accepted-request identity and never replay a failed write.
 * Drain before FAT abandon, buffer release or SRAM handoff. */
bool ln_n58_recovery_filesystem_config(bool writable,unsigned max_read_sectors,uint32_t timeout_us,
    struct ln_fat32_config *config);
bool ln_n58_recovery_filesystem_drain(void);
struct ln_n58_wal_update;
/* Native inactive-slot OFFER publication only after full staged-image
 * write/readback/flush and exclusive FAT retirement. Re-recovers namespace
 * before Root publication and again after all3 copies/idle. published means
 * the exact new Root and current DATA were independently recovered; it is not
 * boot execution, attempt/healthy ACK or consumer installation completion.
 * No USB caller, host Root/masks or automatic replay of failures. Retain the
 * update/image/work exclusively through the whole operation. */
bool ln_n58_recovery_update_publish(struct ln_n58_wal_update *update);
/* Complete native staging-to-OFFER job over this owner's already prepared
 * exclusive FAT context. Uses the existing update owner, survives internal
 * lease rotations, drains failures and only then publishes/re-recovers Root.
 * No OS entry/healthy ACK or ordinary USB installation caller is supplied. */
bool ln_n58_recovery_update_stage(unsigned slot,const uint8_t *image,unsigned bytes,
    struct ln_fat32 *prepared_files,uint32_t now,uint32_t timeout_us);
/* Native filesystem discovery/proof, under the same private MEDIA owner. */
bool ln_n58_recovery_system_prepare(bool writable,uint32_t now,uint32_t timeout_us);
bool ln_n58_recovery_system_ready(void);
/* Complete native discovery -> protected set proof -> canonical target open
 * -> inactive-slot staging -> OFFER publication/recovery. Input image remains
 * exclusively retained; no host file handle, map or completion proof is used.
 * This still supplies no ordinary USB caller, OS entry or healthy ACK. */
bool ln_n58_recovery_update_install(unsigned slot,const uint8_t *image,unsigned bytes,
    uint32_t now,uint32_t timeout_us);
bool ln_n58_recovery_update_published(void);
/* Native Boot-after-reset recovery, automatically queued once after cold
 * ACTIVE recovery if an unconfirmed attempt remains. First repair a partial
 * current Root, obtain a pristine new lease and re-inventory; publish the
 * shared RESET transition, then independently recover its exact all3 result.
 * Confirmed slot/data remain intact. No OS/image/healthy acknowledgement. */
bool ln_n58_recovery_boot_reset(void);
/* Private selected-image/ATTEMPT preparation under an exclusive, freshly
 * prepared native system-file context. Validity/slot derive from native full
 * readback. Reread chosen image, drain FAT, re-inventory and publish all3 Root
 * ATTEMPT copies, then independently recover exact Root/DATA. No USB caller,
 * image execution, OS healthy ACK or ordinary installation grant. */
bool ln_n58_recovery_boot_load(uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout_us);
bool ln_n58_recovery_boot_prepared(void);
/* CPU-only record derived AFTER independently recovered ATTEMPT publication.
 * Binds exact Root/slot/LNOS and retained INS2 SRAM source. No USB-supplied
 * fields, image entry, OS healthy ACK or NAND admission follows from encoding. */
bool ln_n58_recovery_boot_handoff(uint8_t out[512]);
/* Requires the exact Root-aware OS ABI descriptor; legacy reader images refuse.
 * Publish RAM handoff only after the verified native ATTEMPT. The native SRAM
 * copy performs hardware/cache shutdown. No USB caller or cold auto-entry is
 * enabled by the diagnostic profile. The separate STANDALONE_CANDIDATE
 * coordinates native capture/open/activation and this entry automatically;
 * actual executing-OS validation and HEALTHY are still independent. */
bool ln_n58_recovery_boot_enter(void);
void ln_n58_recovery_media_cancel(void);
bool ln_n58_recovery_media_take(struct ln_n58_wal_io_result *result);
/* Isolated read-only RAM owner: fresh slice0 reads one physical page under
 * the frozen source. Later slices retain its exact epoch/page. Uncertainty
 * holds that source active and unsafe. No ECC/write/reuse authority. */
bool ln_n58_recovery_maintenance_physical(uint32_t selector,unsigned bytes,uint8_t out[64]);
#endif
