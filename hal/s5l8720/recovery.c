#include "recovery.h"
#ifdef LINNET_N58_RECOVERY_CANDIDATE
#include "hal/api/core.h"
#include "hal/api/platform.h"
#include "hal/api/input.h"
#include "hal/api/display.h"
#ifdef LINNET_N58_STANDALONE_CANDIDATE
#include "targets/nano4g-n58s/board.h"
#endif
#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_RECOVERY_LINK_CANDIDATE)
#define LN_N58_RECOVERY_STARTUP 1
#include "targets/nano4g-n58s/bootstrap/startup_selection.h"
#endif
#include "hal/arm1176/state.h"
#include "memory_policy.h"
#include "memory_layout.h"
#include "native_boot.h"
#include "targets/nano4g-n58s/bootstrap/native_recovery_update.h"
#include "targets/nano4g-n58s/bootstrap/erased.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "startup_trace.h"
#ifdef LINNET_IMAGE_OS
#include "disk_group.h"
#endif
#include "targets/nano4g-n58s/bootstrap/media_page.h"
#include "targets/nano4g-n58s/bootstrap/storage_timing.h"
#include "targets/nano4g-n58s/bootstrap/nand_write.h"
#include "kernel/runtime.h"
#include "services/storage/storage.h"
#include "hal/api/ata.h"
#include "hal/api/audio.h"
#include "pcm_dma.h"
#endif
#include "os_usb.h"
#include "nand_policy.h"
#include "linnet_build.h"
#include "boot/include/linnet_bytes.h"
#include "targets/nano4g-n58s/bootstrap/recovery_region.h"
#include "targets/nano4g-n58s/bootstrap/recovery_installation.h"
#if defined(LINNET_N58_RAM_COLD_R_CACHE) && (!defined(LINNET_N58_RAM_MAINTENANCE) || defined(LINNET_N58_RAM_QUARANTINE))
#error "Cold recovery cache reconstruction requires isolated read-only RAM maintenance"
#endif
#if defined(LINNET_N58_RAM_QUARANTINE) && (!defined(LINNET_N58_RAM_MAINTENANCE) || !defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) || !defined(LINNET_N58_NAND_WRITE_CANDIDATE) || defined(LINNET_N58_STANDALONE_CANDIDATE))
#error "Metadata retirement requires its isolated RAM writer without automatic slot entry"
#endif
#if defined(LINNET_N58_RAM_MAINTENANCE) && !defined(LINNET_N58_RAM_QUARANTINE) && (defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) || defined(LINNET_N58_NAND_WRITE_CANDIDATE) || defined(LINNET_N58_STANDALONE_CANDIDATE))
#error "Read-only RAM maintenance cannot contain a persistent writer or automatic slot entry"
#endif
#include "targets/nano4g-n58s/bootstrap/recovery_context_scan.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_mount.h"
#include "targets/nano4g-n58s/bootstrap/volume_raw_source.h"
#include "targets/nano4g-n58s/bootstrap/volume_initial.h"
#include "targets/nano4g-n58s/bootstrap/boot_page.h"
#ifdef LINNET_N58_RAM_MAINTENANCE
#include "targets/nano4g-n58s/bootstrap/ftl_control.h"
#include "targets/nano4g-n58s/bootstrap/media_page.h"
#endif
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
#include "targets/nano4g-n58s/bootstrap/native_wal_publish.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_media.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_io.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_reclaim.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_fat.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_evacuate.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_merge.h"
#include "targets/nano4g-n58s/bootstrap/native_root_rebuild.h"
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
#include "targets/nano4g-n58s/bootstrap/journal_plan.h"
#endif
#include "targets/nano4g-n58s/bootstrap/native_wal_update.h"
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
#include "targets/nano4g-n58s/bootstrap/native_wal_relocate_commit.h"
#include "targets/nano4g-n58s/bootstrap/native_recovery_rebind.h"
#include "targets/nano4g-n58s/bootstrap/journal_plan.h"
#endif
#include "targets/nano4g-n58s/bootstrap/native_wal_files.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_boot.h"
#include "targets/nano4g-n58s/bootstrap/native_boot_handoff.h"
#include "targets/nano4g-n58s/bootstrap/initial_pool.h"
#include "targets/nano4g-n58s/bootstrap/recovery_file.h"
#include "targets/nano4g-n58s/bootstrap/recovery_pool.h"
#include "targets/nano4g-n58s/bootstrap/media_page.h"
#include "boot/include/sha256.h"
#include "targets/nano4g-n58s/bootstrap/volume_boot.h"
#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_RECOVERY_LINK_CANDIDATE)
#include "targets/nano4g-n58s/bootstrap/native_apple_restore.h"
#endif
extern void ln_n58_filesystem_abort(void),ln_n58_filesystem_poll(void);
extern void ln_n58_filesystem_status(uint8_t out[64]),ln_n58_filesystem_image_status(uint8_t out[64]);
extern bool ln_n58_filesystem_image_request(unsigned action);
extern bool ln_n58_filesystem_media_matches(uint32_t first_page,uint32_t pages);
extern bool ln_n58_filesystem_partition(uint32_t epoch,uint64_t *first,uint64_t *sectors);
#endif
extern void ln_n58_nand_identify(uint8_t out[64]);
extern bool ln_n58_nand_dma_idle(void);
extern void ln_n58_volume_poll(void);
extern uint32_t ln_n58_volume_source_epoch(void);
extern void ln_n58_volume_begin(void),ln_n58_volume_abort(void);
enum {R_WAIT,R_DISCOVER,R_REGION,R_CONTEXT,R_NATIVE,R_INITIAL,R_LEGACY,R_READY,R_FAILED,
    R_INITIAL_BASE,R_LEASE_SCAN,R_DATA_SCAN,R_FIRST_LEASE,R_VERIFY_LEASE,R_FIRST_READY,
    R_ROLLBACK_AUDIT,R_ROLLBACK_FAT,R_ROLLBACK_IMAGE,R_ROLLBACK_READY,R_CLOSED_REPAIR,
    R_POOL_DISSOLVE,R_POOL_MOUNT,R_CLOSE_ROOT,R_CLOSE_DONE,
    R_REPAIR_FAT,R_REPAIR_IMAGE,R_REPAIR_SCAN,R_REPAIR_ROOT,R_REPAIR_VERIFY,R_REPAIR_CONTEXT,
    R_CAPTURE_FAT,R_CAPTURE_FILE,R_CAPTURED,R_CAPTURE_MAP,R_OPEN_NAMESPACE,R_ACTIVATING,
    R_MEDIA_LEASE,R_MEDIA_READY,R_MEDIA_RECLAIM,R_MEDIA_DATA_RECLAIM,R_MEDIA_EVACUATE,R_UPDATE_ROOT,R_UPDATE_FILE,R_SYSTEM_FILES,R_BOOT_RESET,
    R_BOOT_IMAGE,R_BOOT_ATTEMPT,R_OS_RECOVERY_IMAGE,R_OS_HEALTHY,
    R_MEDIA_MERGE_COPY,R_MEDIA_MERGE_PUBLISH,R_ROOT_GC_PUBLISH,R_ROOT_GC_REBUILD,R_MAINTENANCE_CONTROL,R_DRAIN_PLAN_SCAN,R_DRAIN_CONTROLLER,R_DRAIN_BUILD,R_DRAIN_SAVE,
    R_CLOSED_GC_PUBLISH,R_CLOSED_GC_REBUILD,R_CLOSED_GC_LINEAGE,R_MEDIA_GROUP_CENSUS};
#if defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) && defined(LINNET_IMAGE_BOOT)
#define LN_N58_DRAIN_SHUTDOWN 1
static bool drain_requested,recovery_update_running;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
static bool recovery_update_drain_pending;
static uint8_t recovery_update_drain_sha256[32];
#endif
static unsigned drain_slots,drain_remaining,recovery_update_bytes;
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
static bool closed_gc_capture_collect(void);
#endif
static uint8_t recovery_update_slot_sha256[32];
#endif
#ifdef LINNET_N58_RAM_MAINTENANCE
static struct {
    struct ln_n58_ftl_control control;
    uint8_t context[4096];
    uint32_t epoch;
    bool complete;
} maintenance_control;
static bool maintenance_control_begin(void);
static void maintenance_control_poll(void);
#endif
#ifdef LINNET_N58_RAM_QUARANTINE
static struct {
    uint64_t old_lease,new_lease;
    uint32_t weak,ce,block,committed;
    uint8_t retired[10],index_sha256[32],mapping_sha256[32];
    bool started,published,recovering,complete;
} maintenance_retirement;
static bool maintenance_retirement_begin(void);
static bool maintenance_retirement_recover(void);
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
struct refill_inventory {
    uint8_t request[32],lease[32],snapshot[32],mapping[32],pins[32];
    uint8_t head[32];
    uint32_t head_generation;
    uint32_t epoch,slots,committed,sequence,minimum,erased[3],weak[3];
    struct ln_n58_wal_data_unit unit[80];
    uint8_t physical[80];
    struct ln_n58_wal_data_entry index[LN_N58_WAL_DATA_SLOTS];
};
#endif
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
static uint8_t root_gc_prefix[LN_N58_ROOT_GC_PREFIX_BYTES]
    __attribute__((section(".root_gc_prefix"),aligned(32)));
#endif
static struct {
    struct ln_n58_recovery_installation installation;
    struct ln_n58_journal_root hardware;
    struct ln_n58_recovery_root membership,candidate;
    struct ln_n58_recovery_region region;
    struct ln_n58_recovery_scan maps;
    struct ln_n58_context_scan context;
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    struct ln_n58_recovery_source source;
    struct ln_n58_wal_mount native;
#ifndef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    struct ln_n58_wal_mount_work native_work;
#endif
    struct ln_image_info image;
    _Alignas(32) uint8_t raw[4352],logical[1536],projection[4096],map[LN_N58_RECOVERY_MAP_MAX],init[4096],fragment[1404];
    uint8_t descriptor[256],ids[64];
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    struct {
        struct ln_n58_wal_writer io;
        struct ln_n58_wal_publish publication;
        struct ln_n58_wal_publish_work publish_work;
        struct ln_n58_initial_pool pool;
#ifndef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        uint8_t snapshot[LN_N58_WAL_SNAPSHOT_MAX];
#endif
        uint8_t root_sha256[32];
        uint8_t closed[4096],closed_sha256[32];
        unsigned baseline_bytes,reference_index,reference_count,reference_bytes;
        unsigned close_member;
        uint32_t repair_epoch,repair_mask;
        bool round,verified,rollback_requested,close_requested,close_round,strict_audit,pool_proved,verify_close,close_complete;
        bool repair_requested,repair_complete,drain_closing;
        bool initial_repair,initial_repair_has_lease;
        bool activating,activated;
        struct ln_n58_wal_io media;
        struct ln_n58_wal_io_work media_work;
        struct ln_n58_wal_reclaim media_metadata,media_data;
        struct ln_n58_wal_reclaim_work media_reclaim_work;
        struct ln_n58_wal_evacuate media_evacuation;
        /* Evacuation and full-group merge have distinct source epochs. Their
         * retired work can share this CPU reservation, never a DMA allocation. */
        union {
            struct ln_n58_wal_evacuate_work media_evacuation_work;
            struct ln_n58_wal_merge_copy_work media_merge_work;
        };
        struct ln_n58_wal_merge_copy media_merge;
        struct ln_n58_root_rebuild root_rebuild;
        struct ln_n58_root_rebuild_work root_rebuild_work;
        uint8_t root_gc_sha256[32];
        unsigned root_gc_operation,root_gc_cycles;
        bool root_gc_checked,root_gc_verify,root_gc_rebuilt;
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
        struct ln_n58_closed_root_authority closed_authority;
        uint8_t closed_gc_sha256[32];
        uint8_t closed_gc_expected[32];
        unsigned closed_gc_cycles,closed_gc_operation,closed_gc_victims;
        unsigned closed_gc_parent_mask,closed_gc_parent_next;
        uint8_t closed_gc_parent[3][1536];
        bool closed_gc_requested,closed_gc_verify,closed_gc_rebuilt;
#endif
        struct ln_n58_wal_fat files;
        bool files_released;
        bool media_requested,media_resume,media_cleanup_round,media_evacuated,media_merge_requested,media_fold_recovered;
        bool media_warm,media_merge_before_evacuation;
        unsigned metadata_steps;
        struct ln_n58_wal_update *update;
        bool update_published,update_verified;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        bool update_checkpointed;
#endif
        struct ln_n58_wal_update update_stage;
        struct ln_n58_wal_update_work update_work;
        struct ln_n58_wal_files system;
        const uint8_t *install_image;
        uint32_t install_slot,install_bytes,install_deadline;
        bool install_requested;
        bool reset_checked,reset_requested,reset_lease_ready,reset_published,reset_verified;
        uint8_t reset_sha256[32];
        _Alignas(32) struct ln_n58_wal_boot boot;
        struct ln_n58_wal_boot_work boot_work;
        bool boot_published,boot_verified;
        uint8_t boot_sha256[32];
        struct {
            struct ln_n58_recovery_file file;
            struct ln_n58_recovery_slice slices[1024];
            struct ln_n58_recovery_pins pins;
            struct ln_n58_recovery_pool_work pool;
            struct ln_n58_recovery_root desired;
            uint8_t desired_wire[4096],desired_sha256[32];
            uint8_t nonce[32],root_sha256[32],init_sha256[32];
            uint32_t mapper_epoch,mapped_index,mapped_bytes;
            bool started,complete,opening,opened;
        } capture;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        struct refill_inventory retained_inventory;
        uint8_t retained_sha256[32];
        uint32_t retained_epoch;
        bool retained_checked;
#endif
    } first;
#endif
/* The native owner is CPU state and staging, not a DMA allocation. Every
 * physical NAND callback retains its independent volume.data/raw DMA staging.
 * Resident BSS is already cached and bounded below ECC/controller memory;
 * admission still explicitly clears the full owner before authenticating it.
 * Preserve the original R1 and non-native reservation and object exactly. */
} work
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    __attribute__((section(".bss.native_recovery"),aligned(32)));
#else
    __attribute__((section(".recovery_native"),aligned(32)));
#endif
_Static_assert(sizeof(work)<=0x00100000u,"Recovery candidate exceeds existing recovery reservation");
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* All mount/index/BASE scratch is CPU-owned. Raw reads DMA into volume.raw
 * and copy out only after idle; writes stage through volume.data/raw. This
 * reservation never grants a DMA range or aliases the uncached workspace.
 * Keep its complete lifetime and every output exclusion, including artifacts
 * and diagnostics, alongside the separately cached publication snapshot. */
static struct ln_n58_wal_mount_work cached_native_work
    __attribute__((section(".media_workspace.mount"),aligned(32)));
#define NATIVE_WORK cached_native_work
#define publication_snapshot ln_n58_os_media_snapshot
#define snapshot_separate(p,n) \
    (handoff_separate((p),(n),publication_snapshot,sizeof(publication_snapshot))&& \
     handoff_separate((p),(n),&os_map_observation,sizeof(os_map_observation))&& \
     handoff_separate((p),(n),os_files,sizeof(os_files))&& \
     handoff_separate((p),(n),&NATIVE_WORK,sizeof(NATIVE_WORK))&& \
     handoff_separate((p),(n),&work,sizeof(work)))
static void clear_publication_snapshot(void){
    uint8_t *p=(uint8_t *)&NATIVE_WORK;
    for(unsigned n=0;n<sizeof(NATIVE_WORK);n++)p[n]=0;
    for(unsigned n=0;n<sizeof(publication_snapshot);n++)publication_snapshot[n]=0;
}
#else
#define NATIVE_WORK work.native_work
#define publication_snapshot work.first.snapshot
#define snapshot_separate(p,n) true
#endif
static uint32_t phase,error,next,reads,found,corrected;
static uint32_t discovery_region_epoch;
static uint32_t source_epoch=1;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) || defined(LINNET_N58_RECOVERY_LINK_CANDIDATE)
static bool observed_root_current(void){
    const struct ln_n58_recovery_root_scan *root=&work.region.scan;
    if(!root->complete||root->active||root->error||root->unsafe_latched)return false;
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    /* The raw owner already authenticated this physical Root. A typed warm
     * renewal advances callback epochs while retaining that immutable scan.
     * Report it only through the exact current all3 media-owner binding. */
    if(work.native.root_admission_epoch&&work.native.epoch==source_epoch)
        return work.native.root_admission_epoch==root->epoch&&
            ln_n58_wal_io_root_current(&work.first.media,root,source_epoch);
#endif
    return root->epoch==source_epoch;
}
#endif
static bool unsafe;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
static bool repair_hold,repair_claimed,repair_image_requested,repair_quiesced;
static uint32_t repair_slot,repair_bytes;
static uint8_t repair_root_sha256[32],repair_image_sha256[32],repair_image_build[32];
#ifdef LN_N58_DRAIN_SHUTDOWN
static bool apple_storage_requested;
static uint8_t apple_storage_request[160];
static bool apple_restore_requested,apple_restore_admitted;
static uint8_t apple_restore_request[160],apple_storage_terminal[512];
/* Compiler-free package feature declaration, inside the fully hashed paired
 * Recovery image. It advertises code support, never hardware qualification. */
__attribute__((used,section(".native_recovery_update")))
static const uint32_t apple_restore_feature[]={0x344e4e4cu,0x31465241u,1u,32u,1285u,3u,0u,0u};
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
__attribute__((used,section(".native_recovery_update")))
#ifdef LINNET_N58_CLOSED_GC_PAIRED
static const uint32_t closed_gc_feature[]={0x344e4e4cu,0x31434743u,1u,32u,1285u,3u,1u,0u};
#else
static const uint32_t closed_gc_feature[]={0x344e4e4cu,0x31434743u,1u,32u,1285u,3u,0u,0u};
#endif
#endif
static struct ln_n58_apple_restore *apple_restore_controller(void){
    return (void *)(uintptr_t)LN_N58_CODEC_START;
}
static struct ln_n58_apple_restore_work *apple_restore_workspace(void){
    return (void *)(uintptr_t)((LN_N58_CODEC_START+sizeof(struct ln_n58_apple_restore)+7u)&~7u);
}
#endif
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static struct ln_n58_native_boot_handoff os_boot;
static bool os_started,os_root_admitted,os_recovery_verified,os_quiesced;
static unsigned os_recovery_slice,os_recovery_bytes;
#include "hal/s5l8720/recovery_map_observation.inc"
/* Distinct lifetimes: confirmation never reuses a retired adapter or its
 * buffers. The ordinary block adapter switches only after the new lease. */
/* CPU-only FAT adapters share the existing cached media reservation. NAND
 * DMA remains in volume.raw/data; explicitly initialize this NOLOAD lifetime. */
static struct ln_n58_wal_fat os_files[2] __attribute__((section(".media_workspace"),aligned(32)));
static bool os_health_requested,os_health_published,os_health_verified;
static bool os_update_requested;
static bool os_relocation_owned;
static void os_relocation_poll(void);
static bool relocation_collecting(void);
static bool relocation_budget(void);
static struct {
    uint8_t request[256];
    uint8_t request_sha256[32],foreground_inventory_sha256[32];
    uint32_t foreground_epoch,failed_merge_epoch;
    uint32_t goal,result,rounds,drain_remaining,merge_probe_epoch,merge_probe_hits;
    bool accepted,active,started,drain_merge_pending,merge_recovery_pending;
} os_media_job;
#ifdef LINNET_IMAGE_OS
enum group_phase { GROUP_IDLE, GROUP_QUEUED, GROUP_PROGRAM, GROUP_ADOPT, GROUP_COMPLETE, GROUP_DECLINED };
static struct {
    enum group_phase phase;
    const uint8_t *payload;
    uint8_t sha[32];
    uint32_t logical,target,sequence,normalize_epoch;
    uint32_t recheck_epoch,weak[3],recheck_slot,recheck_check;
    bool reclaim;
    struct ln_n58_wal_baseline baseline;
} group_write;
static bool group_mapping_current(void);
static unsigned media_head_floor(void);
static struct ln_n58_wal_data promoted_census __attribute__((section(".media_workspace"),aligned(32)));
#endif
static void os_media_fault_capture(void);
static void os_merge_fault_capture(uint32_t);
static uint8_t os_health_sha256[32];
static bool handoff_span(const void *,unsigned);
static bool handoff_separate(const void *,unsigned,const void *,unsigned);
#endif
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool ff(const uint8_t *p,unsigned n){return ln_n58_erased_bytes(p,n);}
#ifdef LN_N58_DRAIN_SHUTDOWN
static unsigned drain_gate;
static uint32_t apple_storage_fault[15];
static void drain_failure_capture(unsigned why);
#endif
static void fail(unsigned why){
#if defined(LN_N58_DRAIN_SHUTDOWN) && defined(LINNET_N58_RECOVERY_LINK_CANDIDATE)
    if(apple_storage_requested)drain_failure_capture(why);
#endif
    error=why;phase=R_FAILED;
}
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
#include "hal/s5l8720/update_fault_record.inc"
#endif
static bool read_page(unsigned ce,unsigned row){
    if(unsafe||work.source.epoch!=source_epoch||work.source.active||work.source.unsafe_latched||!work.source.read||!ln_n58_nand_dma_idle()){
        unsafe=true;fail(7);return false;
    }
    work.source.active=true;reads++;
    enum ln_n58_recovery_read_result r=work.source.read(work.source.context,ce,row,work.raw,work.hardware.physical_bytes);
    if(r!=LN_N58_RECOVERY_READ_IDLE||!work.source.active||work.source.unsafe_latched||!ln_n58_nand_dma_idle()){
        if(r!=LN_N58_RECOVERY_READ_FAILED||work.source.unsafe_latched||!ln_n58_nand_dma_idle())unsafe=true;
        work.source.active=false;fail(7);return false;
    }
    work.source.active=false;return true;
}
#ifdef LN_N58_DRAIN_SHUTDOWN
static bool paired_recovery_root_admitted(void){
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    unsigned slot=r->state.boot.confirmed_slot;
    if(slot>=2u||r->state.boot.attempt_pending||
       r->state.slot_bytes[slot]!=recovery_update_bytes||
       !equal(r->state.slot_sha256[slot],recovery_update_slot_sha256,32))return false;
    /* A completed save changes ownership before this independent remount.
     * Admit only that exact locally published DRAIN Root. The context and
     * sealed plan still undergo their normal cold-recovery validation. */
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(recovery_update_drain_pending)return apple_storage_requested&&
        r->native_ownership==LN_N58_RECOVERY_NATIVE_DRAIN&&
        equal(work.region.scan.latest_digest,recovery_update_drain_sha256,32);
#endif
    return r->native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE;
}
static bool paired_recovery_installation(void){
    const uint8_t *slot=(const uint8_t *)(uintptr_t)LINNET_STAGE_ADDRESS;
    const uint8_t *selected;
    struct ln_image_info info;
    static const uint8_t own_build[32]=LINNET_BUILD_ID_BYTES;

    if(!ln_n58_recovery_installation_image(&work.installation,
           (const uint8_t *)(uintptr_t)LN_N58_RECOVERY_IMAGE_START,work.installation.recovery_bytes,&work.image)||
       !ln_n58_native_boot_image_capable(slot,recovery_update_bytes)||
       !ln_n58_native_recovery_update(slot,recovery_update_bytes,work.installation.recovery_sha256,&selected,&info)||
       !equal(info.build_id,own_build,32))return false;
    struct ln_sha256 hash;
    ln_sha256_init(&hash);ln_sha256_update(&hash,slot,recovery_update_bytes);
    ln_sha256_finish(&hash,recovery_update_slot_sha256);
    return true;
}
#endif

/* The SRAM image is retained by the existing authenticated return contract.
 * No host-provided installation object or saved unit map is accepted. */
static bool installation(void){
    const volatile uint32_t *r=(const volatile uint32_t *)(uintptr_t)0x09fff100u;
    uint32_t source=r[1],bytes=r[2],crc=r[3];
    if(r[0]!=0x31524e4cu||source!=0x22000050u||bytes<256u||bytes>0xffb0u||
       ln_crc32((const void *)(uintptr_t)source,bytes)!=crc)return false;
    if(!ln_n58_recovery_installation_find((const uint8_t *)(uintptr_t)source,bytes,&work.installation))return false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(os_started)return equal(os_boot.installation_id,work.installation.id,32)&&
        os_boot.source_bytes==bytes&&os_boot.source_crc==crc;
#endif
#ifdef LN_N58_DRAIN_SHUTDOWN
    if(recovery_update_running)return paired_recovery_installation();
#endif
    /* The RAM maintainer has its own build identity. Its read-only namespace
     * admission still authenticates the complete installed R against the
     * original guarded source's INS2. It never claims to be that installed R. */
#ifndef LINNET_N58_RAM_MAINTENANCE
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    if(!equal(build,work.installation.recovery_build,32))return false;
#endif
#ifdef LINNET_N58_RAM_MAINTENANCE
#ifdef LINNET_N58_RAM_COLD_R_CACHE
    /* A cold installed R authenticates its full LNOS at08800000. A returned
     * read-only RAM owner may rebuild the separate OS readback cache only
     * from those exact INS2-bound bytes while NAND/DMA is idle. Validate both
     * complete images; no host receipt or retained phase supplies identity. */
    uint8_t *cache=(uint8_t *)(uintptr_t)LN_N58_RECOVERY_IMAGE_START;
    const uint8_t *cold=(const uint8_t *)(uintptr_t)0x08800000u;
    unsigned length=work.installation.recovery_bytes;
    if(ln_n58_recovery_installation_image(&work.installation,cache,length,&work.image))return true;
    if(length>LN_N58_RECOVERY_IMAGE_BYTES||!ln_n58_nand_dma_idle()||
       !ln_n58_recovery_installation_image(&work.installation,cold,length,&work.image))return false;
    for(unsigned n=0;n<length;n++)cache[n]=cold[n];
    return ln_n58_recovery_installation_image(&work.installation,cache,length,&work.image);
#else
    /* The OS independently reloads the exact installed R into its dedicated
     * immutable readback reservation. The older bootstrap staging address can
     * contain mutable runtime workspace after the OS has run. */
    return ln_n58_recovery_installation_image(&work.installation,
        (const uint8_t *)(uintptr_t)LN_N58_RECOVERY_IMAGE_START,
        work.installation.recovery_bytes,&work.image);
#endif
#else
    return ln_n58_recovery_installation_image(&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
        work.installation.recovery_bytes,&work.image);
#endif
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static bool os_root_matches(void){
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    unsigned slot=os_boot.slot;
    return slot<2&&r->native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE&&
        work.region.scan.latest_mask==7u&&work.region.scan.latest_pristine_mask==7u&&
        r->state.generation==os_boot.root_generation&&r->state.boot.generation==os_boot.boot_generation&&
        (r->state.boot.attempt_pending?r->state.boot.candidate_slot==slot:r->state.boot.confirmed_slot==slot)&&
        r->state.slot_bytes[slot]==os_boot.image_bytes&&
        equal(r->state.slot_build[slot],os_boot.image_header+36,32)&&
        equal(r->state.slot_sha256[slot],os_boot.image_sha256,32)&&
        equal(work.region.scan.latest_digest,os_boot.root_sha256,32);
}
#include "hal/s5l8720/recovery_map_observation_impl.inc"
/* One physical page per foreground turn. R is read from the selected Root's
 * hash-bound map, never from a host file or the retained previous executable. */
static void os_recovery_poll(void){
    unsigned entries=(work.reference.bytes-132u)/12u;
    uint8_t *stage=(uint8_t *)(uintptr_t)LN_N58_RECOVERY_IMAGE_START;
    if(os_recovery_slice<entries){
        struct ln_n58_recovery_slice slice;
        if(!ln_n58_recovery_map_slice(work.map,work.reference.bytes,os_recovery_slice,&slice)||
           os_recovery_bytes>work.installation.recovery_bytes||
           slice.bytes>work.installation.recovery_bytes-os_recovery_bytes){fail(59);return;}
        if(!read_page(slice.ce,slice.row))return;
        int corrected=ln_n58_media_page_decode(work.raw,work.hardware.physical_bytes,
            work.region.scan.latest.state.parity[slice.ce],true,NATIVE_WORK.decoded);
        if(corrected<0){fail(59);return;}
        for(unsigned n=0;n<slice.bytes;n++)stage[os_recovery_bytes+n]=NATIVE_WORK.decoded[slice.offset+n];
        os_map_observe_page(os_recovery_slice,work.raw);
        os_recovery_bytes+=slice.bytes;os_recovery_slice++;return;
    }
    if(os_recovery_bytes!=work.installation.recovery_bytes||
       !ln_n58_recovery_installation_image(&work.installation,stage,os_recovery_bytes,&work.image)||
       !ln_n58_wal_mount_begin(&work.native,&work.region.scan,work.init,work.map,work.reference.bytes,
            &work.source,&NATIVE_WORK)){fail(59);return;}
    os_map_observation.verified=true;
    os_recovery_verified=true;phase=R_NATIVE;
}
#endif
static bool hardware(void){
    ln_n58_nand_identify(work.ids);
    if(!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned ce=0;ce<4;ce++){
        if(ln_read_le32(work.ids+16u*ce)||ff(work.ids+16u*ce+4,12)||
           (ce&&!equal(work.ids+4,work.ids+16u*ce+4,12)))return false;
        for(unsigned j=0;j<12;j++)work.hardware.chip_id[ce][j]=work.ids[16u*ce+4+j];
    }
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==ln_read_le32(work.ids+4)){
            if(profile)return false;profile=ln_n58_nand_profiles+n;
        }
    if(!profile)return false;
    work.hardware.physical_blocks=profile->blocks;work.hardware.physical_bytes=4096u+profile->spare;
    return ln_n58_volume_raw_source_open(&work.source,&work.hardware,source_epoch);
}
static bool membership(void){
    const struct ln_n58_recovery_root *r=&work.candidate;
    return r->native_ownership&&r->state.physical_blocks==work.hardware.physical_blocks&&
        r->state.physical_bytes==work.hardware.physical_bytes&&
        equal(r->state.chip_id,work.hardware.chip_id,sizeof(work.hardware.chip_id))&&
        ln_n58_recovery_installation_matches(&work.installation,r);
}
static bool discover_root(unsigned ce,unsigned row,bool seeded){
    unsigned member=ln_read_le32(work.logical+16);
    if(member>=3u||!ln_n58_recovery_root_frame_record(work.logical,member,&work.candidate,work.projection))return true;
    if(!membership()||work.candidate.state.anchor_bank[member]!=ce||
       row<(work.candidate.state.apple_bytes+1535u)/1536u||
       ((seeded||found)&&!ln_n58_recovery_root_same_membership(&work.membership,&work.candidate)))return false;
    if(!seeded&&!found)work.membership=work.candidate;
    found++;return true;
}
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
/* First terminal media failure, copied before fail() replaces its phase.
 * This is CPU state only: no callback, NAND read, retry or ownership change. */
static uint32_t media_failure[14];
static void capture_media_failure(unsigned why){
    if(media_failure[0]||why!=46u)return;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_reclaim *r=&work.first.media_metadata;
    uint32_t flags=(p->active?1u:0u)|(p->complete?2u:0u)|(p->unsafe_latched?4u:0u)|
        (p->baseline_merged?8u:0u)|(work.first.io.active?16u:0u)|(work.source.active?32u:0u)|
        (r->active?64u:0u)|(r->complete?128u:0u)|(r->unsafe_latched?256u:0u)|
        (p->reclamation_started?512u:0u)|(p->data_reclamation_started?1024u:0u)|
        (work.source.unsafe_latched?2048u:0u)|(work.first.io.unsafe_latched?4096u:0u);
    const uint32_t v[]={1u,phase,why,source_epoch,p->phase,p->error,p->failed_phase,
        p->member,p->index,p->parts,p->verified_leases,flags,r->phase,r->error};
    for(unsigned n=1;n<14u;n++)media_failure[n]=v[n];
    media_failure[0]=1u;
}
static void write_fail(unsigned why){
    capture_media_failure(why);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    update_fault_metadata85(why);
#endif
    if(work.source.unsafe_latched||work.first.io.unsafe_latched||work.first.publication.unsafe_latched||
       NATIVE_WORK.data.unsafe_latched||ln_n58_volume_boot_unsafe()||!ln_n58_nand_dma_idle())unsafe=true;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(os_started&&os_update_requested)
        ln_n58_startup_trace(230u,phase,why,work.native.error);
#endif
    fail(why);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(os_started&&os_update_requested)
        ln_n58_recovery_os_io_fault(2u,-(int)why,work.first.media.op,work.first.media.sectors);
    if(os_started&&os_media_job.accepted&&os_media_job.active)os_media_fault_capture();
#endif
}
static void merge_failure(unsigned event,uint32_t prior_phase){
    write_fail(64);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    os_merge_fault_capture((event<<16)|(prior_phase&0xffffu));
#else
    (void)event;(void)prior_phase;
#endif
}
static bool capture_open_root(void){
    const struct ln_n58_recovery_root *source=&work.region.scan.latest;
    struct ln_n58_recovery_root *desired=&work.first.capture.desired;
    if(!ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)||
       source->state.generation>=UINT64_MAX-1u||
       work.first.capture.mapped_bytes!=work.installation.recovery_bytes)return false;
    *desired=*source;
    desired->state.generation++;desired->state.mount_generation=desired->state.generation;
    desired->state.flags=LN_N58_JOURNAL_ROOT_OPEN;
    desired->native_ownership=LN_N58_RECOVERY_NATIVE_INITIAL;
    desired->map_schema=1;desired->map=work.reference;
    desired->state.control_usn=ln_read_le32(work.init+52);
    desired->state.data_sequence=ln_read_le32(work.init+56);
    for(unsigned n=0;n<3;n++)desired->state.controls[n]=ln_read_le16(work.init+64+2u*n);
    for(unsigned n=0;n<128;n++)((uint8_t *)desired->state.vfl_sha256)[n]=work.init[208+n];
    static const uint8_t domain[8]={'L','N','N','4','O','P','I','1'};
    struct ln_sha256 hash;uint8_t operation[32];ln_sha256_init(&hash);
    ln_sha256_update(&hash,domain,8);ln_sha256_update(&hash,work.first.capture.root_sha256,32);
    ln_sha256_update(&hash,work.reference.sha256,32);ln_sha256_update(&hash,work.first.capture.init_sha256,32);
    ln_sha256_finish(&hash,operation);
    for(unsigned n=0;n<32;n++){
        desired->state.mount_nonce[n]=work.first.capture.nonce[n];
        desired->state.previous_sha256[n]=work.first.capture.root_sha256[n];
        desired->state.context_sha256[n]=work.first.capture.init_sha256[n];
        desired->state.operation_id[n]=operation[n];
        desired->state.semantic_id[n]=operation[n];
    }
    if(!ln_n58_recovery_root_same_membership(source,desired)||
       !ln_n58_recovery_root_encode(desired,work.first.capture.desired_wire,work.projection)||
       !ln_n58_recovery_root_decode(work.first.capture.desired_wire,&work.candidate,work.projection))return false;
    *desired=work.candidate;
    ln_sha256_init(&hash);ln_sha256_update(&hash,work.first.capture.desired_wire,4096);
    ln_sha256_finish(&hash,work.first.capture.desired_sha256);return true;
}
static bool capture_poll(void){
    if(phase==R_OPEN_NAMESPACE){
        uint32_t epoch=work.first.capture.mapper_epoch,inventory=0;
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
        if(ln_n58_volume_namespace_space_shortage(epoch,&work.first.capture)){
            if(!closed_gc_capture_collect())write_fail(78);
            return true;
        }
#endif
        if(ln_n58_volume_namespace_complete(epoch,&work.first.capture,&inventory)){
            if(inventory>=UINT32_MAX-1u){write_fail(44);return true;}
            work.first.capture.opened=true;source_epoch=inventory+1u;
            ln_n58_filesystem_abort();ln_n58_volume_abort();
            if(!hardware()){unsafe=true;fail(2);return true;}
            next=found=0;phase=R_DISCOVER;return true;
        }
        if(!ln_n58_volume_namespace_poll(epoch,&work.first.capture))write_fail(44);
        return true;
    }
    if(phase!=R_CAPTURE_FAT&&phase!=R_CAPTURE_FILE&&phase!=R_CAPTURE_MAP)return false;
    if(unsafe||!ln_n58_nand_dma_idle()||
       ln_n58_volume_source_epoch()!=work.first.capture.mapper_epoch||
       !ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)||
       !equal(work.region.scan.latest_digest,work.first.capture.root_sha256,32)){
        write_fail(37);return true;
    }
    if(phase==R_CAPTURE_MAP){
        struct ln_n58_recovery_capture *c=&work.first.capture.file.capture;
        if(!ln_n58_recovery_map_validate(&c->policy,work.map,work.reference.bytes,work.reference.sha256)){
            write_fail(41);return true;
        }
        if(work.first.capture.mapped_index<c->count){
            struct ln_n58_recovery_slice slice;
            if(!ln_n58_recovery_map_slice(work.map,work.reference.bytes,work.first.capture.mapped_index,&slice)||
               slice.offset>4096u||slice.bytes>4096u-slice.offset||
               work.first.capture.mapped_bytes>work.installation.recovery_bytes||
               slice.bytes>work.installation.recovery_bytes-work.first.capture.mapped_bytes||
               !ln_n58_volume_capture_read(work.first.capture.mapper_epoch,slice.ce,slice.row,work.raw)){
                write_fail(41);return true;
            }
            int bits=ln_n58_media_page_decode(work.raw,work.hardware.physical_bytes,
                work.region.scan.latest.state.parity[slice.ce],true,work.projection);
            if(bits<0){write_fail(41);return true;}
            uint8_t *stage=(uint8_t *)(uintptr_t)0x08800000u;
            for(unsigned n=0;n<slice.bytes;n++)stage[work.first.capture.mapped_bytes+n]=work.projection[slice.offset+n];
            work.first.capture.mapped_bytes+=slice.bytes;work.first.capture.mapped_index++;corrected+=(uint32_t)bits;
            return true;
        }
        uint8_t evidence[1024];
        if(work.first.capture.mapped_bytes!=work.installation.recovery_bytes||
           !ln_n58_recovery_installation_image(&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
                work.first.capture.mapped_bytes,&work.image)||
           !ln_n58_recovery_map_validate(&c->policy,work.map,work.reference.bytes,work.reference.sha256)||
           !ln_n58_volume_evidence(work.first.capture.mapper_epoch,evidence)||!equal(evidence,work.init+2048u,1024)||
           !ln_n58_volume_capture_complete(work.first.capture.mapper_epoch,&work.first.capture)){
            write_fail(42);return true;
        }
        if(!capture_open_root()){write_fail(43);return true;}
        work.first.capture.complete=true;phase=R_CAPTURED;return true;
    }
    if(phase==R_CAPTURE_FAT){
        ln_n58_filesystem_poll();uint8_t status[64];ln_n58_filesystem_status(status);
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return true;}
        if(ln_read_le32(status+8)==10u||ln_read_le32(status+12)){write_fail(38);return true;}
        if(ln_read_le32(status+8)!=9u)return true;
        uint64_t first,sectors;
        const struct ln_n58_recovery_root *r=&work.region.scan.latest;
        if(!ln_n58_filesystem_media_matches(r->state.media_first_page,r->state.media_pages)||
           !ln_n58_filesystem_partition(work.first.capture.mapper_epoch,&first,&sectors)||
           !ln_n58_recovery_file_begin(&work.first.capture.file,&work.region.scan,&work.installation,
                work.first.capture.nonce,first,sectors,work.first.capture.slices,1024,work.map)){
            write_fail(38);return true;
        }
        phase=R_CAPTURE_FILE;return true;
    }
    struct ln_n58_recovery_file *file=&work.first.capture.file;
    ln_n58_recovery_file_poll(file);
    if(file->unsafe_latched||!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return true;}
    if(file->phase==LN_N58_RFILE_FAILED){write_fail(39);return true;}
    if(file->phase!=LN_N58_RFILE_READY)return true;
    work.reference.bytes=file->table_bytes;
    work.reference.fragments=(file->table_bytes+LN_N58_RECOVERY_FRAGMENT_DATA-1u)/LN_N58_RECOVERY_FRAGMENT_DATA;
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,work.map,file->table_bytes);
    ln_sha256_finish(&hash,work.reference.sha256);
    if(!ln_n58_recovery_pins_build(&work.first.capture.pins,&file->capture.policy,&work.reference,
            work.map,file->table_bytes)||
       !ln_n58_recovery_pool_from_volume(&work.region.scan,&file->capture,&work.reference,
            work.map,file->table_bytes,&work.first.capture.pins,1u,&work.first.capture.pool,work.init)){
        write_fail(40);return true;
    }
    ln_sha256_init(&hash);ln_sha256_update(&hash,work.init,4096);
    ln_sha256_finish(&hash,work.first.capture.init_sha256);
    if(!ln_n58_volume_capture_begin(work.first.capture.mapper_epoch,&work.first.capture,&work.region.scan,
        &work.installation,&file->capture,&work.reference,work.map,file->table_bytes,
        &work.first.capture.pins,work.init)){
        write_fail(41);return true;
    }
    /* The exact serialized map now drives independent physical double reads,
     * BCH, full image validation and an unchanged original admission check.
     * Native publication ownership and all3 map/context/OPEN still precede
     * any lease or write admission. */
    phase=R_CAPTURE_MAP;return true;
}
static bool native_namespace(unsigned ownership,bool partial){
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(r->native_ownership!=ownership||r->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       work.region.prefix_good!=15u||work.region.prefix_bad||work.region.unreadable||work.region.primary_tail_bad||
       !work.region.scan.latest_mask||(work.region.scan.latest_mask&~7u)||
       (work.region.scan.latest_pristine_mask&~work.region.scan.latest_mask)||
       (!partial&&(work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u))||
       work.region.scan.unreadable_mask)return false;
    for(unsigned ce=0;ce<4;ce++)if(work.region.prefix_corrected[ce])return false;
    return ln_n58_recovery_scan_matches(&work.maps,&work.region.scan,r,7u)&&
        ln_n58_context_scan_matches(&work.context,&work.region.scan,r,7u);
}
static bool initial_namespace(bool partial){return native_namespace(LN_N58_RECOVERY_NATIVE_INITIAL,partial);}
static bool pristine_initial(void){return initial_namespace(false);}
static bool first_inventory_begin(void){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    struct ln_n58_context_policy context;
    if(!pristine_initial()||!equal(work.region.scan.latest_digest,work.first.root_sha256,32)||
       !ln_n58_context_policy_from_root(&work.region.scan.latest,&context)||
       !ln_n58_wal_policy_build(&context,work.init,work.region.scan.latest.state.context_sha256,&w->policy)||
       !ln_n58_wal_baseline_decode(&w->policy,work.init,&w->pins,w->blob,work.first.baseline_bytes,
            &w->baseline_work,&w->baseline)||!ln_n58_wal_baseline_original(&w->baseline,work.init)||
       !ln_n58_wal_scan_begin(&w->leases,&w->policy,source_epoch))return false;
    next=0;phase=R_LEASE_SCAN;return true;
}
static bool close_inventory_begin(void){
    if(!pristine_initial()||!equal(work.region.scan.latest_digest,work.first.root_sha256,32))return false;
    uint32_t consumed=work.first.io.consumed_epoch;
    work.first.io=(struct ln_n58_wal_writer){.source=&work.source,.frozen=true,.consumed_epoch=consumed};
    if(!work.first.pool_proved){
        if(!ln_n58_initial_pool_begin(&work.first.pool,&work.first.io,&work.region.scan,work.init,
            work.map,work.reference.bytes,work.raw))return false;
        phase=R_POOL_DISSOLVE;return true;
    }
    if(!ln_n58_volume_raw_writer_bind(&work.source,&work.first.io,&work.region.scan,work.init,work.map,work.reference.bytes)||
       !ln_n58_volume_raw_initial_close_prepare(&work.first.io,work.first.closed))return false;
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,work.first.closed,4096);ln_sha256_finish(&h,work.first.closed_sha256);
    work.first.close_member=0;phase=R_CLOSE_ROOT;return true;
}
static bool repair_scan_begin(bool verify){
    if(source_epoch>=UINT32_MAX-1u||!work.first.repair_epoch||
       work.first.repair_epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle())return false;
    work.membership=work.region.scan.latest;source_epoch++;
    if(!ln_n58_recovery_region_begin(&work.region,&work.membership,source_epoch,work.projection))return false;
    next=0;phase=verify?R_REPAIR_VERIFY:R_REPAIR_SCAN;return true;
}
static bool repair_poll(void){
    if(phase==R_REPAIR_CONTEXT){
        unsigned cap=work.region.scan.capacity;
        if(work.first.repair_epoch!=ln_n58_volume_initial_epoch()||!ln_n58_nand_dma_idle()){write_fail(36);return true;}
        if(next<3u*cap){
            unsigned member=next/cap,ordinal=next%cap;next++;
            unsigned ce=work.region.scan.latest.state.anchor_bank[member];
            unsigned row=(work.region.scan.latest.state.apple_bytes+1535u)/1536u+ordinal;
            reads+=2;
            if(!ln_n58_volume_boot_read(work.first.repair_epoch,ce,row,work.raw)){write_fail(36);return true;}
            bool blank=ff(work.raw,work.hardware.physical_bytes);
            int bits=blank?-1:ln_n58_boot_page_decode(work.raw,work.hardware.physical_bytes,true,work.logical);
            enum ln_n58_recovery_page status=blank?LN_N58_RECOVERY_RAW_FF:bits<0?LN_N58_RECOVERY_OTHER:
                bits?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
            if(!ln_n58_recovery_scan_page(&work.maps,source_epoch,member,ordinal,status,work.logical,work.fragment)||
               !ln_n58_context_scan_page(&work.context,source_epoch,member,ordinal,status,work.logical,work.fragment))write_fail(36);
            return true;
        }
        struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
        if(!ln_n58_recovery_scan_finish(&work.maps,source_epoch)||!ln_n58_context_scan_finish(&work.context,source_epoch)||
           !pristine_initial()){write_fail(36);return true;}
        unsigned bytes=ln_n58_volume_initial_checkpoint(work.first.repair_epoch,&w->policy,work.init,&w->pins,
            &w->baseline_work,w->blob,sizeof(w->blob));
        if(!bytes||!ln_n58_volume_initial_release(work.first.repair_epoch,w->blob,bytes)||source_epoch>=UINT32_MAX-1u){write_fail(36);return true;}
        work.first.baseline_bytes=bytes;work.first.round=!work.first.initial_repair_has_lease;work.first.repair_complete=true;
        for(unsigned n=0;n<32;n++)work.first.root_sha256[n]=work.region.scan.latest_digest[n];
        source_epoch++;if(!hardware()){unsafe=true;fail(2);return true;}
        next=found=0;phase=R_DISCOVER;return true;
    }
    if(phase==R_REPAIR_FAT||phase==R_REPAIR_IMAGE){
        if(!work.first.repair_epoch||work.first.repair_epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle()){
            write_fail(32);return true;
        }
        ln_n58_filesystem_poll();uint8_t status[64];
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return true;}
        if(phase==R_REPAIR_FAT){
            ln_n58_filesystem_status(status);
            if(ln_read_le32(status+8)==10u||ln_read_le32(status+12)){write_fail(32);return true;}
            if(ln_read_le32(status+8)==9u){
                if(!ln_n58_filesystem_media_matches(work.region.scan.latest.state.media_first_page,work.region.scan.latest.state.media_pages)||
                   !ln_n58_filesystem_image_request(1u)){write_fail(32);return true;}
                phase=R_REPAIR_IMAGE;
            }
        }else{
            ln_n58_filesystem_image_status(status);
            if(ln_read_le32(status+8)==6u||ln_read_le32(status+12)){write_fail(32);return true;}
            if(ln_read_le32(status+8)==5u){
                if(ln_read_le32(status+20)!=work.installation.recovery_bytes||
                   !ln_n58_recovery_installation_image(&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
                       work.installation.recovery_bytes,&work.image)||!repair_scan_begin(false))write_fail(32);
            }
        }
        return true;
    }
    if(phase==R_REPAIR_ROOT){
        while(next<3u&&!(work.first.repair_mask&(1u<<next)))next++;
        if(!ln_n58_volume_boot_idle(work.first.repair_epoch,&work.first)){write_fail(33);return true;}
        if(next<3u){
            uint32_t status=work.first.initial_repair?ln_n58_volume_initial_root_repair_program(work.first.repair_epoch,&work.first,next++):
                ln_n58_volume_closed_repair_program(work.first.repair_epoch,&work.first,next++);
            if(status!=1u||!ln_n58_nand_dma_idle())write_fail(33);
            return true;
        }
        if(!repair_scan_begin(true))write_fail(33);return true;
    }
    if(phase!=R_REPAIR_SCAN&&phase!=R_REPAIR_VERIFY)return false;
    if(work.first.repair_epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle()){write_fail(34);return true;}
    if(next<512u){
        unsigned role=next/128u,row=next%128u;next++;
        unsigned ce=role?work.membership.state.anchor_bank[role-1u]:work.membership.state.primary_bank;
        reads+=2;
        if(!ln_n58_volume_boot_read(work.first.repair_epoch,ce,row,work.raw)||
           !ln_n58_recovery_region_page(&work.region,source_epoch,role,row,LN_N58_REGION_READ,
               work.raw,work.logical,work.projection)){write_fail(34);return true;}
        return true;
    }
    if(!ln_n58_recovery_region_finish(&work.region,source_epoch)||work.region.prefix_good!=15u||
       work.region.prefix_bad||work.region.unreadable||work.region.primary_tail_bad||
       !equal(work.region.scan.latest_digest,work.first.closed_sha256,32)){
        write_fail(34);return true;
    }
    for(unsigned ce=0;ce<4;ce++)if(work.region.prefix_corrected[ce]){write_fail(34);return true;}
    if(phase==R_REPAIR_SCAN){
        bool armed;
        if(work.first.drain_closing){
            work.first.repair_mask=7u;
            armed=ln_n58_volume_drain_close_arm(work.first.repair_epoch,&work.first,&work.region.scan,
                work.init,&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
                work.installation.recovery_bytes,work.first.closed_sha256);
        }else{
            work.first.repair_mask=7u&~work.region.scan.latest_pristine_mask;
            armed=work.first.initial_repair?
                ln_n58_volume_initial_root_repair_arm(work.first.repair_epoch,&work.first,&work.region.scan):
                ln_n58_volume_closed_repair_arm(work.first.repair_epoch,&work.first,&work.region.scan);
        }
        if(!armed){write_fail(35);return true;}
        next=0;phase=R_REPAIR_ROOT;return true;
    }
    if(work.first.initial_repair){
        struct ln_n58_context_policy policy;
        if(!ln_n58_volume_initial_root_repair_release(work.first.repair_epoch,&work.first,&work.region.scan)||
           !ln_n58_recovery_root_scan_map(&work.region.scan,source_epoch,&work.policy,&work.reference)||
           !ln_n58_context_policy_from_root(&work.region.scan.latest,&policy)||
           !ln_n58_recovery_scan_begin(&work.maps,&work.policy,&work.reference,work.region.scan.capacity,source_epoch,work.map,sizeof(work.map))||
           !ln_n58_context_scan_begin(&work.context,&policy,work.region.scan.latest.state.context_sha256,
                work.region.scan.capacity,source_epoch,work.init,4096)){write_fail(35);return true;}
        next=0;phase=R_REPAIR_CONTEXT;return true;
    }
    if(!ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)||
       !ln_n58_volume_closed_repair_release(work.first.repair_epoch,&work.first,&work.region.scan)){
        write_fail(35);return true;
    }
    work.first.repair_complete=true;
    if(work.first.drain_closing){
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return true;}
        work.first.drain_closing=false;
#ifndef LN_N58_RECOVERY_STARTUP
        ln_n58_filesystem_abort();ln_n58_volume_abort();ln_platform_hardware_reset();
#endif
        /* An interrupted writeback can complete during a later cold boot.
         * Keep the verified mapper so native startup can continue. */
    }
    phase=R_READY;return true;
}
static bool media_begin(void);
static bool media_merge_choose(unsigned *logical,unsigned *target,bool *preserve){
    *preserve=false;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(os_media_job.active&&os_media_job.goal){
        if(ln_n58_wal_merge_refill_choose(&NATIVE_WORK.data,&work.first.media_merge_work.proposal,logical,target))return true;
    }else
#endif
    if(ln_n58_wal_merge_choose(&NATIVE_WORK.data,&work.first.media_merge_work.proposal,logical,target))return true;
    *preserve=true;
    if(ln_n58_wal_merge_preserving_pins_choose(&NATIVE_WORK.data,&work.first.media_merge_work.proposal,logical,target))return true;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) || defined(LN_N58_DRAIN_SHUTDOWN)
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    bool draining=os_media_job.active&&!os_media_job.goal;
#else
    bool draining=drain_requested;
#endif
    /* A stock log can still be live after every native overlay page has
     * been merged. Fold it through the same checked copy before closing. */
    if(draining){
        *preserve=false;
        if(ln_n58_wal_merge_legacy_choose(&NATIVE_WORK.data,&work.first.media_merge_work.proposal,logical,target))return true;
        *preserve=true;
        return ln_n58_wal_merge_legacy_preserving_pins_choose(&NATIVE_WORK.data,&work.first.media_merge_work.proposal,logical,target);
    }
#endif
    return false;
}
static bool media_fragmented(void){
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    bool reserve=false,victim=false;
    uint32_t reserved[3];unsigned merge_reserve;
    if(!ln_n58_wal_data_merge_reserves(d,reserved,&merge_reserve))return false;
    if(d->overlay.sequence>=UINT32_MAX-1u)return false;
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit unit;
        if(!ln_n58_wal_data_allocator_unit(d,n,&unit))return false;
        if(d->unreadable[n>>5]&(1u<<(n&31u)))continue;
        unsigned append=d->physical_high_water[n];if(append<unit.append)append=unit.append;
        unsigned live=0;
        for(unsigned byte=0;byte<16u;byte++)for(unsigned bit=0;bit<8u;bit++)live+=(unit.committed[byte]>>bit)&1u;
        if(!append&&!live&&!(reserved[n>>5]&(1u<<(n&31u))))reserve=true;
        if(append==128u&&live&&live<128u)victim=true;
    }
    return reserve&&victim;
}
/* A one-unit evacuation can recover at most 128 minus its live pages.
 * Retire the lease for a group copy first only when its checked destination
 * exists and the chosen group empties a whole, physically consumed unit. */
static bool media_productive_merge(void){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    unsigned goal=os_media_job.goal,logical,target,reserve;
    uint32_t reserved[3];bool preserve;
    if(!os_media_job.active||goal<=127u||d->base->logs||d->overlay.sequence>=UINT32_MAX-goal||
       !media_merge_choose(&logical,&target,&preserve)||preserve||
       !ln_n58_wal_data_merge_reserves(d,reserved,&reserve)||reserve!=target)return false;
    unsigned free_pages=0;bool blank=false,releases_unit=false;
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_data_allocator_unit(d,n,&u)||d->physical_high_water[n]>128u||
           (d->unreadable[n>>5]&(1u<<(n&31u))))return false;
        unsigned append=d->physical_high_water[n];if(append<u.append)append=u.append;
        if(append>128u)return false;
        bool ordinary=!(reserved[n>>5]&(1u<<(n&31u)));
        if(ordinary){free_pages+=128u-append;if(!append)blank=true;}
        bool live=false,sole_owner=ordinary&&append==128u&&u.phase==LN_N58_WAL_DATA_ACTIVE;
        for(unsigned byte=0;byte<16u;byte++)if(u.committed[byte]){
            live=true;
            for(unsigned bit=0;sole_owner&&bit<8u;bit++)if(u.committed[byte]&(1u<<bit))
                sole_owner=d->entry[n*128u+byte*8u+bit].lpn/512u==logical;
        }
        /* Other zero-live victims could be erased alongside the evacuation. */
        if(append&&!live)return false;
        if(live&&sole_owner&&!ln_n58_recovery_pins_protected(d->pins,u.ce,(uint32_t)u.block*128u))
            releases_unit=true;
    }
    /* The allocator retains one blank 128-page unit for evacuation. */
    if(blank&&releases_unit){
        unsigned available=free_pages-128u;
        return goal>available+127u;
    }
#endif
    return false;
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* One native BASE program failure may consume a metadata domain per boot.
 * This witness is outside the namespace workspace rebuilt by media_recover.
 * It grants no writes: a full new mount and normal writer admission follow. */
static struct {
    uint8_t root[32],request[32],parent[32],base[32],overlay[32],policy[32],seal[32];
    uint64_t maximum,number;
    uint32_t epoch,boot,unit,ce,block,committed,head_generation;
    bool used,pending;
} base_retirement;
static void base_retirement_digest(const void *data,unsigned bytes,uint8_t out[32]){
    struct ln_sha256 sha;ln_sha256_init(&sha);ln_sha256_update(&sha,data,bytes);ln_sha256_finish(&sha,out);
}
static bool base_retirement_root(void){
    return !unsafe&&os_started&&os_root_admitted&&os_recovery_verified&&os_health_verified&&!os_quiesced&&
        os_media_job.accepted&&os_media_job.active&&os_media_job.started&&os_media_job.goal<=2048u&&
        ln_read_le32(os_media_job.request+132)==os_media_job.goal&&
        os_media_job.result==1u&&!os_update_requested&&work.region.scan.complete&&
        !work.region.scan.active&&!work.region.scan.error&&!work.region.scan.unsafe_latched&&
        work.region.scan.latest_mask==7u&&work.region.scan.latest_pristine_mask==7u;
}
#ifdef LINNET_IMAGE_OS
static bool merged_base_handoff(const struct ln_n58_wal_publish *p){
    const struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
    return m->started&&m->complete&&!m->active&&!m->unsafe_latched&&!m->canceled&&!m->error&&
        m->handed_off&&m->phase==LN_N58_MERGE_READY&&m->page==512u&&m->epoch==p->epoch&&
        m->work==&work.first.media_merge_work&&m->data==p->data&&m->writer==p->writer&&
        m->proposal==p->snapshot&&m->bytes==p->lease.snapshot_bytes&&
        equal(m->proposal_sha256,p->lease.snapshot_sha256,32)&&
        equal(m->base_sha256,p->data->base_sha256,32)&&equal(m->overlay_sha256,p->data->overlay_sha256,32);
}
/* The failed BASE has no LEASE. A HEAD-only C1 rotation can retire its
 * domain only against the intact predecessor checkpoint and original request. */
static bool warm_base_parent(void){
    const struct ln_n58_wal_io *io=&work.first.media;
    const struct ln_n58_wal_heads *heads=&NATIVE_WORK.heads;
    const struct ln_n58_recovery_root_scan *r=&work.region.scan;
    const uint8_t *q=os_media_job.request;
    if(phase!=R_MEDIA_LEASE||!os_media_job.goal||!io->opened||!io->have_head||io->slot>1u||
       io->mount!=&work.native||io->live!=&work.first.publication||io->work!=&work.first.media_work||
       !io->epoch||io->epoch!=source_epoch-1u||ln_read_le32(q+128)!=io->epoch||
       work.native.work!=&NATIVE_WORK||work.native.root!=r||work.native.source!=&work.source||
       work.native.root_admission_epoch!=r->epoch||!equal(io->root_sha256,r->latest_digest,32)||
       !equal(q+80,r->latest_digest,32)||ln_read_le64(q+112)!=r->latest.state.generation||
       ln_read_le32(q+120)!=r->latest.state.boot.generation||ln_read_le32(q+124)!=os_boot.boot_generation)return false;
    const struct ln_n58_wal_mutate *t=&io->transaction[io->slot];
    uint8_t digest[32];base_retirement_digest(q,sizeof(os_media_job.request),digest);
    return equal(digest,os_media_job.request_sha256,32)&&t->work==&io->work->transaction[io->slot]&&
        t->epoch==io->epoch&&t->complete&&t->adopted&&!t->active&&!t->error&&!t->unsafe_latched&&
        t->verified==7u&&t->generation&&t->generation==heads->selected.generation&&
        equal(t->head_sha256,heads->head_sha256,32)&&ln_n58_wal_mount_merge_source(&work.native,source_epoch);
}
static bool base_readback_fault(const struct ln_n58_wal_publish *p,unsigned ce,uint32_t row){
    struct ln_n58_nand_write_fault f;
    if(!ln_n58_nand_write_fault_snapshot(ce,row,p->work->encoded,p->physical_bytes,&f)||
       f.stage!=5u||!f.first_pass||f.first_pass>=f.pass||f.pass>4u||(f.program_completion_status&0x41u)!=0x40u||
       (f.difference&0xffffu)>=p->physical_bytes||f.first_difference!=f.difference||
       !equal(f.expected_sha256,p->encoded_sha256,32)||!equal(f.source_sha256,f.expected_sha256,32)||
       !equal(f.first_raw_sha256,f.raw_sha256,32)||equal(f.raw_sha256,f.expected_sha256,32))return false;
    unsigned mismatches=(1u<<(f.first_pass-1u))|(1u<<(f.pass-1u));
    return f.sample_mask==((mismatches<<4)|(((1u<<f.pass)-1u)^mismatches));
}
#endif
static bool base_program_fault(bool merged,bool require_readback){
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_scan *s=&NATIVE_WORK.leases;
    const struct ln_n58_wal_heads *h=&NATIVE_WORK.heads;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    const struct ln_n58_wal_io *io=&work.first.media;
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata,*dr=&work.first.media_data;
    bool warm=false;
#ifdef LINNET_IMAGE_OS
    if(work.first.media_warm&&!merged&&require_readback)warm=warm_base_parent();
#endif
    if(!base_retirement_root()||
       p->active||p->complete||p->unsafe_latched||p->error!=2u||p->phase!=LN_N58_WAL_PUBLISH_FAILED||
       p->failed_phase!=LN_N58_WAL_PUBLISH_PROGRAM||p->lease_phase||p->baseline_merged!=merged||
       p->mutation_started||p->reclamation_started||p->data_reclamation_started||p->verified_leases||
       p->epoch!=source_epoch||p->writer!=&work.first.io||p->data!=d||p->member>=3u||!p->parts||p->index>=p->parts||
       p->snapshot!=publication_snapshot||p->work!=&work.first.publish_work||
       !p->lease.snapshot_bytes||p->lease.snapshot_bytes>sizeof(publication_snapshot)||
       p->parts!=ln_n58_wal_snapshot_parts(p->lease.snapshot_bytes)||
       p->physical_bytes!=work.region.scan.latest.state.physical_bytes||
       (work.first.media_warm&&!warm)||work.first.media_merge_requested||work.first.media_merge.active||
       work.first.update||work.first.update_stage.active||work.first.reset_requested||
       io->busy||io->pending||io->mutating||io->fenced||io->unsafe_latched||
       m->active||m->paused||m->error||m->unsafe_latched||!m->complete||
       dr->active||dr->paused||dr->error||dr->unsafe_latched||!dr->complete||
       work.source.active||work.source.unsafe_latched||work.source.epoch!=source_epoch||
       work.first.io.active||work.first.io.unsafe_latched||!ln_n58_nand_dma_idle()||
       !s->complete||s->active||s->error||s->unsafe_latched||s->epoch!=source_epoch||
       s->result!=LN_N58_WAL_SCAN_SELECTED||s->selected.members!=7u||s->selected.pristine!=7u||
       !h->complete||h->active||h->error||h->unsafe_latched||h->epoch!=source_epoch||
       (h->selected.generation&&(h->members!=7u||h->pristine!=7u))||
       !d->complete||d->active||d->error||d->unsafe_latched||d->epoch!=source_epoch||
       !equal(p->lease.parent_sha256,s->selected.sha256,32)||p->lease.number<=s->maximum_any||
       !equal(&p->policy,&s->policy,sizeof(p->policy)))return false;
    unsigned unit=p->lease.members[p->member];if(unit>=s->policy.units)return false;
    const struct ln_n58_wal_unit *u=s->policy.unit+unit;
    for(unsigned n=0;n<3u;n++)if(s->selected.lease.members[n]==unit)return false;
    if((s->selected.lease.retired[unit>>3]&(1u<<(unit&7u)))||
       ln_n58_recovery_pins_protected(d->pins,u->ce,(uint32_t)u->block*128u))return false;
    uint32_t backend[4];ln_n58_volume_raw_write_diagnostics(backend);
    if(backend[0]!=1u||backend[1]!=u->ce||backend[2]!=(uint32_t)u->block*128u+p->index||backend[3]!=85u)return false;
#ifdef LINNET_IMAGE_OS
    if(merged&&!merged_base_handoff(p))return false;
    if(!merged&&os_media_job.goal&&work.native.root_admission_epoch&&!warm)return false;
    if(require_readback&&!base_readback_fault(p,u->ce,backend[2]))return false;
#else
    if(require_readback)return false;
#endif
    uint8_t sha[32];base_retirement_digest(p->snapshot,p->lease.snapshot_bytes,sha);
    if(!equal(sha,p->lease.snapshot_sha256,32))return false;
    base_retirement_digest(p->work->encoded,p->physical_bytes,sha);
    return equal(sha,p->encoded_sha256,32);
}
static bool base_retirement_capture(void){
    bool merged=phase==R_MEDIA_MERGE_PUBLISH;
    if(base_retirement.used||(!merged&&phase!=R_MEDIA_LEASE)||
       !base_program_fault(merged,merged||os_media_job.goal))return false;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_scan *s=&NATIVE_WORK.leases;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    const struct ln_n58_wal_heads *h=&NATIVE_WORK.heads;
    unsigned unit=p->lease.members[p->member];const struct ln_n58_wal_unit *u=s->policy.unit+unit;
    base_retirement=(__typeof__(base_retirement)){.maximum=s->maximum_any,.number=p->lease.number,
        .epoch=source_epoch,.boot=os_boot.boot_generation,.unit=unit,.ce=u->ce,.block=u->block,
        .committed=d->committed,.head_generation=h->selected.generation};
    for(unsigned n=0;n<32u;n++){
        base_retirement.root[n]=work.region.scan.latest_digest[n];base_retirement.request[n]=os_media_job.request_sha256[n];
        base_retirement.parent[n]=s->selected.sha256[n];base_retirement.base[n]=d->base_sha256[n];
        base_retirement.overlay[n]=d->overlay_sha256[n];
    }
    base_retirement_digest(&s->policy,sizeof(s->policy),base_retirement.policy);
    /* Seal immutable proof fields; the two lifecycle booleans are excluded. */
    struct ln_sha256 seal;ln_sha256_init(&seal);
    ln_sha256_update(&seal,(const uint8_t *)&base_retirement,6u*32u);
    ln_sha256_update(&seal,(const uint8_t *)&base_retirement.maximum,2u*sizeof(uint64_t)+7u*sizeof(uint32_t));
    ln_sha256_finish(&seal,base_retirement.seal);
    base_retirement.used=base_retirement.pending=true;return true;
}
static bool base_retirement_apply(void){
    if(!base_retirement.pending)return true;
    struct ln_n58_wal_scan *s=&NATIVE_WORK.leases;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    const struct ln_n58_wal_heads *h=&NATIVE_WORK.heads;
    uint8_t sha[32],request[32];base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),request);
    struct ln_sha256 seal;ln_sha256_init(&seal);
    ln_sha256_update(&seal,(const uint8_t *)&base_retirement,6u*32u);
    ln_sha256_update(&seal,(const uint8_t *)&base_retirement.maximum,2u*sizeof(uint64_t)+7u*sizeof(uint32_t));
    ln_sha256_finish(&seal,sha);
    if(!equal(sha,base_retirement.seal,32)||!base_retirement.used||!base_retirement_root()||
       source_epoch!=base_retirement.epoch+1u||os_boot.boot_generation!=base_retirement.boot||
       !equal(base_retirement.root,work.region.scan.latest_digest,32)||
       !equal(base_retirement.request,request,32)||
       !s->complete||s->active||s->error||s->unsafe_latched||s->epoch!=source_epoch||
       s->result!=LN_N58_WAL_SCAN_SELECTED||s->selected.members!=7u||s->selected.pristine!=7u||
       s->maximum_any!=base_retirement.maximum||!equal(s->selected.sha256,base_retirement.parent,32)||
       d->committed!=base_retirement.committed||!equal(d->base_sha256,base_retirement.base,32)||
       !equal(d->overlay_sha256,base_retirement.overlay,32)||h->selected.generation!=base_retirement.head_generation||
       (h->selected.generation&&(h->members!=7u||h->pristine!=7u))||
       base_retirement.unit>=s->policy.units)return false;
    base_retirement_digest(&s->policy,sizeof(s->policy),sha);
    if(!equal(sha,base_retirement.policy,32))return false;
    unsigned unit=base_retirement.unit;const struct ln_n58_wal_unit *u=s->policy.unit+unit;
    if(u->ce!=base_retirement.ce||u->block!=base_retirement.block||
       (s->selected.lease.retired[unit>>3]&(1u<<(unit&7u)))||
       ln_n58_recovery_pins_protected(d->pins,u->ce,(uint32_t)u->block*128u))return false;
    for(unsigned n=0;n<3u;n++)if(s->selected.lease.members[n]==unit)return false;
    uint32_t unreadable[3];for(unsigned n=0;n<3u;n++)unreadable[n]=s->unreadable[n];
    unreadable[unit>>5]|=1u<<(unit&31u);
    if(!ln_n58_wal_unreadable_valid(&s->policy,&s->selected.lease,unreadable))return false;
    for(unsigned n=0;n<3u;n++)s->unreadable[n]=unreadable[n];
    s->maximum_any=base_retirement.number;
    base_retirement.pending=false;return true;
}
#endif
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static unsigned fat_rotation_pages;
static uint32_t blank_checkpoint_epoch;
static bool capture_blank_metadata(void);
static bool rotate_fat_write(void *context,unsigned pages){
    (void)context;
    if(!pages||pages>LN_N58_WAL_RUN_PAGES||fat_rotation_pages||os_media_job.active)return false;
    fat_rotation_pages=pages;
    if(ln_n58_recovery_media_rotate())return true;
    fat_rotation_pages=0;
    return false;
}
#endif
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static bool refill_request_at(bool at_admission,uint32_t root_epoch);
static bool recheck_owner(bool group);
#endif
static bool media_recover(void){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    uint32_t previous_root_epoch=source_epoch;
    if(phase==R_MEDIA_READY&&group_write.phase==GROUP_QUEUED&&work.native.root_admission_epoch&&
       recheck_owner(true)&&ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch))
        previous_root_epoch=work.native.root_admission_epoch;
    bool retain_blank=capture_blank_metadata();
    blank_checkpoint_epoch=0;
    group_write.recheck_epoch=0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    os_media_job.merge_probe_epoch=0;
    work.first.retained_epoch=0;work.first.retained_checked=false;
#endif
    if(source_epoch>=UINT32_MAX-1u||work.first.media.busy||work.first.media.pending||
       work.first.media.fenced||work.first.media.unsafe_latched||!ln_n58_nand_dma_idle()||
       (work.first.media_metadata.paused&&!ln_n58_wal_reclaim_abandon(&work.first.media_metadata))||
       !ln_n58_volume_raw_writer_unbind(&work.first.io)||!ln_n58_volume_raw_source_close(&work.source))return false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    /* Retiring both physical owners ends this foreground lease. The next
     * namespace is independently recovered before DATA reclamation resumes. */
    os_media_job.foreground_epoch=0;
#endif
    source_epoch++;work.first.media_resume=true;work.first.media_warm=false;
    if(!hardware())return false;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(retain_blank)blank_checkpoint_epoch=source_epoch;
#endif
    next=found=0;phase=R_DISCOVER;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    /* The prior membership supplies only the order of the four banks. Both
     * validators inspect all 512 fresh pages before the new Root is used. */
    if(refill_request_at(false,previous_root_epoch)&&work.region.complete&&!work.region.error&&
       !work.region.unsafe_latched){
        if(!ln_n58_recovery_region_begin(&work.region,&work.membership,source_epoch,work.projection))return false;
        discovery_region_epoch=source_epoch;phase=R_REGION;
    }
#endif
    return true;
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static bool maintenance_request_at(bool at_admission,uint32_t root_epoch){
    const uint8_t *q=os_media_job.request;const struct ln_n58_recovery_root_scan *s=&work.region.scan;
    return os_started&&os_root_admitted&&os_recovery_verified&&os_health_verified&&!os_quiesced&&
        os_media_job.accepted&&os_media_job.active&&os_media_job.started&&os_media_job.result==1u&&
        os_media_job.goal<=2048u&&!unsafe&&!os_update_requested&&!base_retirement.pending&&
        !work.first.update&&!work.first.update_stage.active&&!work.first.reset_requested&&!work.first.activating&&
        !work.first.rollback_requested&&!work.first.close_requested&&!work.first.media.busy&&!work.first.media.pending&&
        !work.first.media.mutating&&!work.first.media.fenced&&!work.first.media.unsafe_latched&&
        !work.first.media_warm&&os_boot.slot<2u&&s->epoch==root_epoch&&s->latest_mask==7u&&
        s->latest_pristine_mask==7u&&!s->unreadable_mask&&s->latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE&&
        s->latest.state.boot.confirmed_slot==os_boot.slot&&!s->latest.state.boot.attempt_pending&&
        equal(q+16,os_boot.image_header+36,32)&&equal(q+48,os_boot.installation_id,32)&&
        equal(q+80,s->latest_digest,32)&&ln_read_le64(q+112)==s->latest.state.generation&&
        ln_read_le32(q+120)==s->latest.state.boot.generation&&ln_read_le32(q+124)==os_boot.boot_generation&&
        ln_read_le32(q+128)&&(at_admission?ln_read_le32(q+128)==source_epoch:ln_read_le32(q+128)<source_epoch)&&
        ln_read_le32(q+132)==os_media_job.goal&&
        ln_read_le32(q+252)==ln_crc32(q,252)&&ln_n58_nand_dma_idle();
}
static bool refill_request_at(bool at_admission,uint32_t root_epoch){
    return os_media_job.goal&&maintenance_request_at(at_admission,root_epoch);
}
/* Only a completed destination read can abandon this unpublished copy. A
 * higher epoch must census its programmed prefix before we can try elsewhere. */
static bool recover_merge_blank(unsigned prior){
    const struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
#ifdef LINNET_IMAGE_OS
    if(group_write.phase==GROUP_PROGRAM)return false;
#endif
    if(prior!=LN_N58_MERGE_EMPTY||
       !work.first.media_merge_requested||os_media_job.failed_merge_epoch||
       !maintenance_request_at(false,source_epoch)||work.native.root_admission_epoch||
       m->epoch!=source_epoch||m->data!=&NATIVE_WORK.data||m->work!=&work.first.media_merge_work||
       m->writer!=&work.first.io||m->proposal!=publication_snapshot||!m->started||m->active||m->complete||
       m->unsafe_latched||m->canceled||m->handed_off||m->phase!=LN_N58_MERGE_FAILED||
       m->error!=7u||!m->page||m->page>=512u||work.first.io.frozen||work.first.io.active||
       work.source.active||work.source.unsafe_latched||work.first.io.unsafe_latched||
       work.first.io.consumed_epoch!=source_epoch||work.source.epoch!=source_epoch||
       (m->physical_bytes!=4224u&&m->physical_bytes!=4314u)||m->physical_bytes!=work.hardware.physical_bytes)return false;
    bool one_bit=false;
    for(unsigned i=0;i<m->physical_bytes;i++){
        unsigned difference=255u^m->work->raw[i];
        if(!difference)continue;
        if(one_bit||(difference&(difference-1u)))return false;
        one_bit=true;
    }
    if(!one_bit)return false;
    os_media_job.failed_merge_epoch=source_epoch;os_media_job.merge_recovery_pending=true;
    return media_recover();
}
static bool recovered_merge_target(unsigned logical,unsigned target){
    const struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    if(!os_media_job.merge_recovery_pending)return true;
    if(source_epoch!=os_media_job.failed_merge_epoch+1u||!maintenance_request_at(false,source_epoch)||m->epoch!=os_media_job.failed_merge_epoch||
       m->phase!=LN_N58_MERGE_FAILED||m->error!=7u||m->page>=512u||logical!=m->logical||target==m->target||
       work.native.root_admission_epoch||d->retained_pages||d->epoch!=source_epoch||d->next!=d->slots||
       !equal(d->base_sha256,m->base_sha256,32)||!equal(d->overlay_sha256,m->overlay_sha256,32))return false;
    unsigned present=0;
    for(unsigned i=0;i<d->overlay.units;i++)if(d->unit[i].virtual_block==m->target){
        unsigned ce=d->unit[i].ce;uint16_t destination;
        if(ce>=4u||(present&(1u<<ce))||m->destination[ce]!=d->unit[i].block||
           (d->unreadable[i/32u]&(1u<<(i%32u)))||d->physical_high_water[i]<(m->page+3u-ce)/4u||
           !ln_n58_wal_baseline_physical(d->base,ce,target,&destination)||destination==m->destination[ce])return false;
        present|=1u<<ce;
    }
    return present==15u;
}
static bool refill_request_current(bool at_admission){return refill_request_at(at_admission,source_epoch);}
static bool data_recheck_request_current(void){
    /* A full drain may retain untouched DATA only before a requested merge.
     * Its initial, post-publication and final scans use physical reads. */
    return (os_media_job.goal||work.first.media_merge_requested)&&maintenance_request_at(false,source_epoch);
}
static void refill_copy(void *to,const void *from,unsigned bytes){
    uint8_t *d=to;const uint8_t *s=from;for(unsigned n=0;n<bytes;n++)d[n]=s[n];
}
/* Only the complete physical census can localize an ECC correction. A later
 * corrected payload read makes this handoff ineligible until a fresh census.
 * The index digest binds both the count and the physical unit bitmap. */
static bool refill_corrected_units(const struct ln_n58_wal_data *d,uint32_t weak[3]){
#ifdef LINNET_IMAGE_OS
    return ln_n58_wal_data_weak_units(d,weak);
#else
    weak[0]=weak[1]=weak[2]=0;
    return !d->corrected_bits;
#endif
}
#ifdef LINNET_IMAGE_OS
#include "hal/s5l8720/refill_recheck.h"
/* Read-only refill diagnostics, between the 128-byte startup trace at 0x600
 * and the MSC trace at 0x700. The two rows describe relocation and erase. */
static uint32_t refill_observation[2][6];
static void save_refill_observation(char kind,const uint32_t rows[2][6]){
    uint8_t wire[128]={'L','N','N','4','R','F',(uint8_t)kind,'1'};
    refill_copy(wire+8,os_boot.image_header+36,32);
    refill_copy(wire+40,os_media_job.request+136,32);
    ln_write_le32(wire+72,os_boot.boot_generation);
    for(unsigned i=0;i<2u;i++)for(unsigned j=0;j<6u;j++)
        ln_write_le32(wire+76u+i*24u+j*4u,rows[i][j]);
    ln_write_le32(wire+124,ln_crc32(wire,124));
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x680u);
    for(unsigned i=0;i<8u;i++)saved[i]=0;
    for(unsigned i=8;i<sizeof(wire);i++)saved[i]=wire[i];
    ln_arm1176_barrier();for(unsigned i=0;i<8u;i++)saved[i]=wire[i];ln_arm1176_barrier();
}
static void record_refill_recheck(const struct refill_inventory *c,unsigned retained){
    uint32_t *row=refill_observation[c->head_generation?0u:1u];
    row[0]=source_epoch;for(unsigned i=0;i<3u;i++)row[1u+i]=c->weak[i];
    row[4]=(c->slots-retained)/128u;row[5]=retained;
    save_refill_observation('I',refill_observation);
}
static bool group_admission(unsigned reason){
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    uint32_t flags=(work.first.io.data_readback_corrected?1u:0u)|(work.first.media.have_head?2u:0u)|
        (work.first.media.opened?4u:0u)|(work.first.media_metadata.paused?8u:0u)|(p->reclaim_corrected_members<<8);
    const uint32_t rows[2][6]={{source_epoch,reason,group_write.recheck_slot,flags,d->corrected_bits,d->census_corrected_bits},
        {d->read_corrections.bits,d->read_corrections.base_bits,group_write.weak[0],group_write.weak[1],
         group_write.weak[2],p->head_generation}};
    save_refill_observation('G',rows);return false;
}
#endif
static bool refill_capture(void){
    struct refill_inventory *c=&work.first.retained_inventory;
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    const struct ln_n58_wal_data *d=&w->data;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_reclaim *r=&work.first.media_data,*meta=&work.first.media_metadata;
    bool group_base=false;
#ifdef LINNET_IMAGE_OS
    group_base=phase==R_MEDIA_READY&&group_write.phase==GROUP_QUEUED&&!work.first.media.have_head&&
        !r->erased&&recheck_owner(false)&&ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch);
#endif
    if((!group_base&&(phase!=R_MEDIA_DATA_RECLAIM||!data_recheck_request_current()))||source_epoch>=UINT32_MAX-2u||
       work.native.root!=&work.region.scan||work.native.work!=w||work.native.source!=&work.source||
       work.native.init!=work.init||work.native.map!=work.map||work.native.root_admission_epoch||
       !ln_n58_wal_mount_active_root_repair(&work.native,source_epoch)||!refill_corrected_units(d,c->weak)||
       p->epoch!=source_epoch||p->data!=d||p->writer!=&work.first.io||p->snapshot!=publication_snapshot||
       p->active||!p->complete||p->error||p->unsafe_latched||p->phase!=LN_N58_WAL_PUBLISH_DONE||
       p->baseline_merged||p->mutation_started||p->head_failed||p->pending_head||p->head_owner||p->head_generation||
       !p->reclamation_started||!p->data_reclamation_started||p->verified_leases!=7u||!p->parts||
       p->verified_base[0]!=p->parts||p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       !equal(p->lease.parent_sha256,w->leases.selected.sha256,32)||
       r->live!=p||r->epoch!=source_epoch||r->phase!=LN_N58_WAL_RECLAIM_DONE||r->paused||
       r->units!=d->overlay.units||d->slots!=r->units*128u||
       meta->live!=p||meta->epoch!=source_epoch||meta->active||!meta->complete||meta->paused||
       meta->error||meta->unsafe_latched||meta->phase!=LN_N58_WAL_RECLAIM_DONE||
       meta->verified!=meta->erased||!ln_n58_volume_raw_reclaim_matches(r))return false;
    uint8_t sha[32];ln_n58_wal_data_inventory_digest(d,sha);
    if(!equal(sha,d->inventory_sha256,32))return false;
    for(unsigned i=0;i<r->units;i++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_state_unit(&d->overlay,i,&u)||!equal(&u,d->unit+i,sizeof(u))||
           d->physical_high_water[i]>128u||r->tuple[i].ce!=u.ce||r->tuple[i].block!=u.block)return false;
        if(r->victims[i/32u]&(1u<<(i%32u))){
            for(unsigned n=0;n<sizeof(u.committed);n++)if(u.committed[n])return false;
            if(!d->physical_high_water[i]||ln_n58_recovery_pins_protected(d->pins,u.ce,(uint32_t)u.block*128u))return false;
        }
        c->unit[i]=u;c->physical[i]=(uint8_t)d->physical_high_water[i];
    }
    for(unsigned i=0;i<3u;i++)c->erased[i]=r->victims[i];
    c->head_generation=0;
    c->epoch=source_epoch;c->slots=d->slots;c->committed=d->committed;
    c->minimum=d->minimum;c->sequence=d->overlay.sequence;
    refill_copy(c->index,d->entry,d->slots*sizeof(*d->entry));
    refill_copy(c->snapshot,p->lease.snapshot_sha256,32);refill_copy(c->lease,p->lease_sha256,32);
    refill_copy(c->mapping,d->base->mapping_sha256,32);
    base_retirement_digest(d->pins,sizeof(*d->pins),c->pins);
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),c->request);
    base_retirement_digest(c,sizeof(*c),work.first.retained_sha256);return true;
}
static bool refill_recover(void){
#ifdef LINNET_IMAGE_OS
    bool eligible=phase==R_MEDIA_READY&&(work.first.media.have_head||NATIVE_WORK.data.base==&group_write.baseline)?
        capture_group_inventory():
        phase==R_MEDIA_MERGE_PUBLISH?capture_merged_data():
        phase==R_MEDIA_EVACUATE?capture_evacuated_data():refill_capture();
#else
    bool eligible=refill_capture();
#endif
    if(!media_recover())return false;
    if(eligible)work.first.retained_epoch=source_epoch;
    return true;
}
static bool refill_binding(void){
    const struct refill_inventory *c=&work.first.retained_inventory;
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;const struct ln_n58_wal_data *d=&w->data;
    const struct ln_n58_wal_scan *s=&w->leases;const struct ln_n58_wal_heads *h=&w->heads;
    if(phase!=R_NATIVE||work.native.phase!=LN_N58_WAL_MOUNT_DATA||!data_recheck_request_current()||
       work.first.retained_epoch!=source_epoch||c->epoch>=UINT32_MAX-1u||c->epoch+1u!=source_epoch||
       work.native.epoch!=source_epoch||!work.native.active||work.native.error||work.native.unsafe_latched||
       work.native.root!=&work.region.scan||work.native.work!=w||work.native.source!=&work.source||
       work.native.init!=work.init||work.native.map!=work.map||work.first.io.source||work.first.io.program||
       work.first.io.erase||work.first.io.idle||work.first.io.active||work.first.io.unsafe_latched||
       work.first.io.consumed_epoch!=c->epoch||work.source.epoch!=source_epoch||!work.source.active||
       work.source.unsafe_latched||!work.source.read||d->epoch!=source_epoch||d->source!=&work.source||
       d->work!=&w->data_work||d->entry!=w->index||d->base!=&w->baseline||d->pins!=&w->pins||
       d->init!=work.init||!d->active||d->complete||d->error||d->unsafe_latched||
       !d->overlay.units||d->overlay.units>80u||!d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||
       d->slots!=c->slots||d->slots!=128u*d->overlay.units||d->minimum!=c->minimum||d->overlay.sequence!=c->sequence||
       !s->complete||s->active||s->error||s->unsafe_latched||s->epoch!=source_epoch||
       s->selected.members!=7u||s->selected.pristine!=7u||s->selected.lease.number!=s->maximum_any||
       !equal(s->selected.sha256,c->lease,32)||!equal(s->selected.lease.snapshot_sha256,c->snapshot,32)||
       w->snapshot.complete_mask!=7u||w->snapshot.pristine_mask!=7u||w->snapshot.damaged_mask||
       w->snapshot.unreadable_mask||w->snapshot.epoch!=source_epoch||w->snapshot.data!=w->blob||
       !h->complete||h->active||h->error||h->unsafe_latched||h->epoch!=source_epoch||
       h->selected.generation!=c->head_generation||h->damaged_mask||
       w->baseline.wire!=w->blob||w->baseline.policy!=&w->policy||
       !equal(d->base_sha256,c->snapshot,32)||!equal(w->baseline.mapping_sha256,c->mapping,32))return false;
    if(c->head_generation){
        unsigned expected=1u;
#ifdef LINNET_IMAGE_OS
        if(group_write.phase==GROUP_QUEUED)expected=work.first.publication.head_generation;
#endif
        if(c->head_generation!=expected||h->members!=7u||h->pristine!=7u||d->overlay.wire!=w->head+256u||
           !equal(h->head_sha256,c->head,32))return false;
    }else if(h->members||h->pristine||d->overlay.wire!=w->baseline.overlay.wire)return false;
    for(unsigned n=0;n<3u;n++)if(h->high_water[n]!=w->snapshot.parts+1u+c->head_generation)return false;
    uint8_t sha[32];base_retirement_digest(c,sizeof(*c),sha);
    if(!equal(sha,work.first.retained_sha256,32))return false;
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),sha);
    if(!equal(sha,c->request,32))return false;
    base_retirement_digest(d->pins,sizeof(*d->pins),sha);
    if(!equal(sha,c->pins,32))return false;
    for(unsigned i=0;i<d->overlay.units;i++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_state_unit(&d->overlay,i,&u)||!equal(&u,d->unit+i,sizeof(u))||
           (c->head_generation&&!equal(&u,&c->unit[i],sizeof(u)))||
           u.ce!=c->unit[i].ce||u.block!=c->unit[i].block||u.virtual_block!=c->unit[i].virtual_block||
           !equal(u.committed,c->unit[i].committed,sizeof(u.committed)))return false;
    }
    return true;
}
static bool refill_watermarks(const struct ln_n58_wal_data *d,const struct refill_inventory *c){
    bool valid=true;
    unsigned retained=0;
    for(unsigned unit=0;valid&&unit<d->overlay.units;unit++){
        bool erased=(c->erased[unit/32u]&(1u<<(unit%32u)))!=0;
        unsigned expected=erased&&!c->head_generation?0u:c->physical[unit];
        bool reread=(c->weak[unit/32u]&(1u<<(unit%32u)))!=0;
        if(c->physical[unit]==UINT8_MAX){
            /* Newly released legacy blocks have no preceding DATA inventory. */
            if(!reread||erased||d->physical_high_water[unit]>128u){valid=false;break;}
            expected=d->physical_high_water[unit];
        }
        if(!erased&&!reread)retained+=128u;
        valid=d->physical_high_water[unit]==expected&&
            d->high_water[unit]==(expected>d->unit[unit].append?expected:d->unit[unit].append)&&
            !(d->unreadable[unit/32u]&(1u<<(unit%32u)));
    }
    return valid&&d->retained_pages==retained&&!d->retained_verified_epoch;
}
/* Only DATA in physically untouched units can use prior read evidence. Every
 * erased unit and both ends of a relocation get 128 physical reads each. Pin
 * accounting and final BASE, overlay, inventory and Root fences are common. */
static bool refill_data_poll(void){
    struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    struct refill_inventory *c=&work.first.retained_inventory;
    if(work.native.phase!=LN_N58_WAL_MOUNT_DATA)return false;
    if(!work.first.retained_epoch){
        if(work.first.retained_checked||d->retained_pages||d->retained_verified_epoch){fail(10);return true;}
        return false;
    }
    if(!work.first.retained_checked){
        if(d->next||d->retained_pages||d->retained_verified_epoch){fail(10);return true;}
        if(!refill_binding()){work.first.retained_epoch=0;return false;}
        work.first.retained_checked=true;
    }
    if(d->next<d->slots&&d->slots<=LN_N58_WAL_DATA_SLOTS){
        unsigned unit=d->next/128u;
        if((c->erased[unit/32u]|c->weak[unit/32u])&(1u<<(unit%32u)))return false;
        if(!ln_n58_wal_data_retain(d,source_epoch,c->index,c->physical[unit]))fail(10);
        return true;
    }
    bool valid=refill_binding()&&d->next==d->slots&&d->committed==c->committed&&
        equal(d->entry,c->index,d->slots*sizeof(*d->entry));
    valid=valid&&refill_watermarks(d,c);
    work.first.retained_epoch=0;work.first.retained_checked=false;
    if(!valid){fail(10);return true;}
    if(d->retained_pages)d->retained_verified_epoch=source_epoch;
#ifdef LINNET_IMAGE_OS
    if(!work.first.publication.baseline_merged&&group_write.phase!=GROUP_QUEUED&&group_write.phase!=GROUP_ADOPT)
        record_refill_recheck(c,d->retained_pages);
#endif
    return false;
}
#else
#define refill_recover media_recover
#endif
static bool media_warm_renew(void){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    if(!ln_n58_volume_raw_writer_renew(&work.first.media,&work.first.media_metadata,&work.first.media_data)){
        write_fail(48);return false;
    }
    source_epoch=work.source.epoch;
    if(!ln_n58_wal_publish_begin(&work.first.publication,&w->leases,&w->heads,&w->data,&work.first.io,
        publication_snapshot,sizeof(publication_snapshot),&work.first.publish_work)){write_fail(46);return false;}
    work.first.media_warm=true;phase=R_MEDIA_LEASE;return true;
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* For an exclusive positive C1, use the same adopted-HEAD checkpoint as
 * HEAD renewal. A fragmented volume with no already-obsolete DATA unit
 * will next evacuate under a new lease. The mandatory recovery after that
 * DATA program still precedes any DATA erase or capacity grant. */
static bool foreground_checkpoint_available(void){
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata,*r=&work.first.media_data;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    if(phase!=R_MEDIA_READY||!refill_request_current(true)||work.native.root_admission_epoch||
       work.native.work!=&NATIVE_WORK||work.native.root!=&work.region.scan||
       work.native.source!=&work.source||p->data!=d||p->writer!=&work.first.io||
       p->epoch!=source_epoch||p->reclaim_corrected_members||!work.first.media.have_head||
       !ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)||
       m->live!=p||m->epoch!=source_epoch||m->active||m->paused||!m->complete||
       m->error||m->unsafe_latched||m->phase!=LN_N58_WAL_RECLAIM_DONE||m->erased!=m->verified||
       (p->data_reclamation_started&&(r->live!=p||r->epoch!=source_epoch||!r->complete||r->active||
            r->paused||r->error||r->unsafe_latched||r->phase!=LN_N58_WAL_RECLAIM_DONE||r->erased||r->verified))||
       d->corrected_bits||!d->overlay.units||d->overlay.units>80u||
       d->unreadable[0]||d->unreadable[1]||d->unreadable[2])return false;
    for(unsigned n=0;n<d->overlay.units;n++){
        if(!d->physical_high_water[n])continue;
        bool live=false;
        for(unsigned b=0;b<sizeof(d->unit[n].committed);b++)live|=d->unit[n].committed[b]!=0;
        if(!live)return false;
    }
    return media_fragmented();
}
static bool foreground_data_current(void){
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    if(!os_media_job.foreground_epoch)return !(os_media_job.active&&work.native.root_admission_epoch);
    if(!os_media_job.active||!os_media_job.started||os_media_job.result!=1u||
       os_media_job.foreground_epoch!=source_epoch||work.native.epoch!=source_epoch||
       !work.native.root_admission_epoch||work.source.epoch!=source_epoch||
       work.first.publication.data!=d||d->epoch!=source_epoch||d->entry!=NATIVE_WORK.index||
       !d->overlay.units||d->overlay.units>80u||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||d->slots!=128u*d->overlay.units)return false;
    uint8_t sha[32];ln_n58_wal_data_inventory_digest(d,sha);
    return equal(sha,d->inventory_sha256,32)&&equal(sha,os_media_job.foreground_inventory_sha256,32);
}
static unsigned media_head_floor(void){
    unsigned parts=work.first.publication.parts;
    if(parts>=127u)return 0;
    return 127u-parts<64u?127u-parts:64u;
}
static bool os_media_refresh_adapter(void){
    /* BEGIN is exposed only by the exclusive MSC loop, after every ATA/file
     * request is retired. Full native maintenance may monotonically compact
     * Root metadata. Refresh the stopped adapter only from the freshly
     * verified all3 owner; no saved host Root or open request is reused. */
    struct ln_n58_wal_fat *a=os_files+(os_health_published&&os_health_verified?1u:0u);
    if(!a->bound||a->poisoned||a->pending||a->issued||a->waiting_rotation||
       a->buffer||a->io!=&work.first.media||
       a->disk_sectors!=(uint64_t)work.first.publication.policy.context.media_pages*8u||
       !ln_n58_wal_io_buffer_available(&work.first.media,a,sizeof(*a)))return false;
    for(unsigned n=0;n<32;n++)a->root_sha256[n]=work.first.media.root_sha256[n];
    return true;
}
#endif
/* Each publication/reconstruction lifetime is retired before the complete
 * namespace and WAL are independently recovered under a higher source epoch.
 * This does not resume a media adapter, close ACTIVE or enter Apple. */
static bool root_gc_recover(bool unbind){
    if(source_epoch>=UINT32_MAX-2u||!ln_n58_nand_dma_idle()||
       (unbind&&!ln_n58_volume_raw_writer_unbind(&work.first.io))||
       !ln_n58_volume_raw_source_close(&work.source))return false;
    source_epoch++;if(!hardware())return false;
    next=found=0;phase=R_DISCOVER;return true;
}
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
/* The paired image may initiate a new CLOSED transaction only when the
 * complete INS2-authenticated fallback is the capable image pinned at build.
 * Cold fallback execution independently verifies its own build and image. */
static bool closed_gc_capable(void){
    if(!installation())return false;
    if(recovery_update_running){
#ifdef LINNET_N58_CLOSED_GC_FALLBACK_SHA256_BYTES
        static const uint8_t expected[32]=LINNET_N58_CLOSED_GC_FALLBACK_SHA256_BYTES;
        return equal(work.installation.recovery_sha256,expected,32);
#else
        return false;
#endif
    }
    return true;
}
static bool closed_gc_capture_collect(void){
    uint32_t inventory=0;
    if(phase!=R_OPEN_NAMESPACE||unsafe||recovery_update_running||work.first.closed_gc_cycles>=3u||
       work.region.scan.latest.state.generation>=UINT64_MAX-9u||!closed_gc_capable()||
       !ln_n58_volume_namespace_release_for_gc(work.first.capture.mapper_epoch,&work.first.capture,&inventory))return false;
    ln_n58_filesystem_abort();ln_n58_volume_abort();
    if(!ln_n58_nand_dma_idle()||inventory<source_epoch||inventory>=UINT32_MAX-2u){unsafe=true;return false;}
    for(unsigned n=0;n<32;n++)work.first.closed_gc_expected[n]=work.first.capture.root_sha256[n];
    work.first.capture=(__typeof__(work.first.capture)){0};work.first.closed_gc_requested=true;
    source_epoch=inventory+1u;
    if(!hardware()){unsafe=true;return false;}
    next=found=0;phase=R_DISCOVER;return true;
}
static bool closed_gc_drain_budget(const struct ln_n58_recovery_root_scan *h,unsigned slots){
    if(h->latest.state.generation>=UINT64_MAX-10u)return false;
    uint32_t free[3];
    for(unsigned n=0;n<3;n++){
        if(h->free_pages[n]<slots)return false;
        free[n]=h->free_pages[n]-slots;
    }
    struct ln_n58_journal_plan plan;
    return ln_n58_journal_plan_map(h->capacity,free,h->latest.state.generation+2u,1u,0,0,false,&plan);
}
static bool closed_gc_publication(unsigned operation){
    /* Cold CLOSED maintenance belongs to the immutable fallback. The paired
     * image only reserves space for that pinned fallback before DRAIN. */
    if(recovery_update_running||!closed_gc_capable()||
       !ln_n58_closed_root_bind(&work.first.closed_authority,&work.source,&work.installation,
            &work.region,source_epoch,&work.first.root_rebuild_work.closed_proof)||
       !ln_n58_volume_raw_closed_gc_begin(&work.first.closed_authority,operation))return false;
    work.first.closed_gc_operation=operation;
    if(operation==LN_N58_NATIVE_ROOT_GC_INTENT)work.first.closed_gc_requested=false;
    phase=R_CLOSED_GC_PUBLISH;return true;
}
static bool closed_gc_poll(void){
    if(phase==R_CLOSED_GC_LINEAGE){
        const struct ln_n58_recovery_root_scan *h=&work.region.scan;
        unsigned cap=h->capacity,at=work.first.closed_gc_parent_next;
        if(at<3u*cap){
            unsigned member=at/cap,row=(h->latest.state.apple_bytes+1535u)/1536u+at%cap;
            work.first.closed_gc_parent_next++;
            if(!read_page(h->latest.state.anchor_bank[member],row))return true;
            int bits=ln_n58_boot_page_decode(work.raw,work.hardware.physical_bytes,true,work.logical);
            if(bits==0&&equal(work.logical+32,h->latest.state.previous_sha256,32)&&
               ln_n58_recovery_root_frame_record(work.logical,member,&work.candidate,work.projection)&&
               membership()&&ln_n58_recovery_root_same_membership(&work.candidate,&h->latest)&&
               work.candidate.state.generation+1u==h->latest.state.generation){
                for(unsigned n=0;n<1536;n++)work.first.closed_gc_parent[member][n]=work.logical[n];
                work.first.closed_gc_parent_mask|=1u<<member;
            }
            return true;
        }
        if(!ln_n58_closed_root_bind(&work.first.closed_authority,&work.source,&work.installation,
                &work.region,source_epoch,&work.first.root_rebuild_work.closed_proof)){write_fail(78);return true;}
        for(unsigned a=0;a<3;a++)for(unsigned b=a+1u;b<3;b++){
            unsigned mask=(1u<<a)|(1u<<b);
            if((work.first.closed_gc_parent_mask&mask)==mask&&
               ln_n58_closed_root_gc_lineage(&work.first.closed_authority,work.first.closed_gc_parent[a],a,
                    work.first.closed_gc_parent[b],b,&work.first.root_rebuild_work.closed_proof)){
                if(!closed_gc_publication(LN_N58_NATIVE_ROOT_GC_REPAIR))write_fail(78);
                return true;
            }
        }
        unsigned legacy_peers=0;
        for(unsigned member=0;member<3;member++)if(work.first.closed_gc_parent_mask&(1u<<member)){
            if(ln_n58_recovery_root_frame_record(work.first.closed_gc_parent[member],member,&work.candidate,work.projection)&&
               (work.candidate.native_ownership==LN_N58_RECOVERY_NATIVE_DRAIN||
                work.candidate.native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL)&&
               work.candidate.state.flags==LN_N58_JOURNAL_ROOT_OPEN&&
               work.candidate.state.phase==LN_N58_JOURNAL_ROOT_STABLE&&membership()&&
               ln_n58_recovery_root_same_membership(&work.candidate,&h->latest)&&
               work.candidate.state.generation+1u==h->latest.state.generation){
                const uint8_t domain[8]={'L','N','N','4',
                    work.candidate.native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL?'I':'D','C','L','1'};
                struct ln_sha256 hash;uint8_t claim[32];
                ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);
                ln_sha256_update(&hash,h->latest.state.previous_sha256,32);ln_sha256_finish(&hash,claim);
                if(equal(claim,h->latest.state.operation_id,32)&&equal(claim,h->latest.state.semantic_id,32))legacy_peers++;
            }
        }
        static const uint8_t zero[32]={0};
        bool genesis=h->latest.state.generation==1u&&equal(h->latest.state.previous_sha256,zero,32);
        if(legacy_peers<2u&&!genesis){write_fail(78);return true;}
        /* Ordinary interrupted DRAIN/INITIAL close and canonical CLOSED
         * genesis retain their separate legacy/FAT/exact-R repair admission. */
        if(!ln_n58_volume_raw_source_close(&work.source)){unsafe=true;fail(7);return true;}
        ln_n58_volume_begin();phase=R_LEGACY;return true;
    }
    if(phase==R_CLOSED_GC_PUBLISH){
        if(ln_n58_volume_raw_closed_gc_complete(&work.first.closed_authority,work.first.closed_gc_sha256)){
            for(unsigned n=0;n<32;n++)work.first.closed_gc_expected[n]=work.first.closed_gc_sha256[n];
            work.first.closed_gc_verify=true;
            if(!root_gc_recover(false))write_fail(78);
        }else if(!ln_n58_volume_raw_closed_gc_poll(&work.first.closed_authority))write_fail(78);
        return true;
    }
    if(phase==R_CLOSED_GC_REBUILD){
        if(work.first.root_rebuild.active){
            if(!ln_n58_root_rebuild_poll(&work.first.root_rebuild,ln_time_us()))write_fail(78);
        }else if(!work.first.root_rebuild.complete)write_fail(78);
        else{
            for(unsigned n=0;n<32;n++)work.first.closed_gc_expected[n]=work.region.scan.latest_digest[n];
            if(!root_gc_recover(true))write_fail(78);
            else work.first.closed_gc_rebuilt=true;
        }
        return true;
    }
    return false;
}
/* Called after the independent full region scan, before either FAT access or
 * a startup choice can retire this source. A cold INTENT always finishes first. */
static bool closed_gc_region(void){
    const struct ln_n58_recovery_root_scan *h=&work.region.scan;
    const struct ln_n58_recovery_root *r=&h->latest;
    if(work.first.closed_gc_verify){
        if(!equal(h->latest_digest,work.first.closed_gc_sha256,32)){write_fail(78);return true;}
        work.first.closed_gc_verify=false;
        if(work.first.closed_gc_operation==LN_N58_NATIVE_ROOT_GC_CLOSE){
            work.first.closed_gc_cycles++;work.first.closed_gc_rebuilt=false;work.first.closed_gc_requested=false;
        }
    }
    if(r->state.phase==LN_N58_JOURNAL_ROOT_INTENT){
        if(r->state.victim>=3u||!closed_gc_capable()){write_fail(78);return true;}
        unsigned peers=7u&~(1u<<r->state.victim);
        if((h->latest_pristine_mask&peers)!=peers){
            if(!closed_gc_publication(LN_N58_NATIVE_ROOT_GC_REPAIR))write_fail(78);
        }else if(work.first.closed_gc_rebuilt){
            if(!closed_gc_publication(LN_N58_NATIVE_ROOT_GC_CLOSE))write_fail(78);
        }else{
            work.first.io=(struct ln_n58_wal_writer){.source=&work.source,.frozen=true};
            work.first.root_rebuild=(struct ln_n58_root_rebuild){0};
            if(!ln_n58_closed_root_bind(&work.first.closed_authority,&work.source,&work.installation,
                    &work.region,source_epoch,&work.first.root_rebuild_work.closed_proof)||
               !ln_n58_volume_raw_closed_rebuild_bind(&work.source,&work.first.io,&work.first.closed_authority,
                    &work.first.root_rebuild,&work.first.root_rebuild_work)||
               !ln_n58_root_rebuild_closed_begin(&work.first.root_rebuild,&work.first.closed_authority,
                    &work.first.io,root_gc_prefix,sizeof(root_gc_prefix),&work.first.root_rebuild_work,
                    ln_time_us(),120000000u))write_fail(78);
            else phase=R_CLOSED_GC_REBUILD;
        }
        return true;
    }
    if(r->state.phase!=LN_N58_JOURNAL_ROOT_STABLE)return false;
    if(h->latest_pristine_mask!=7u){
        if(recovery_update_running||!closed_gc_capable()){write_fail(78);return true;}
        work.first.closed_gc_parent_mask=work.first.closed_gc_parent_next=0;
        phase=R_CLOSED_GC_LINEAGE;
        return true;
    }
    if(!work.first.closed_gc_requested)return false;
    if(work.first.closed_gc_cycles>=3u){write_fail(78);return true;}
    struct ln_n58_journal_plan plan;
    if(!ln_n58_journal_plan_map(h->capacity,h->free_pages,r->state.generation,1u,0,0,false,&plan)||
       (work.first.closed_gc_victims&(1u<<plan.victim[0]))){write_fail(78);return true;}
    work.first.closed_gc_victims|=1u<<plan.victim[0];
    if(!closed_gc_publication(LN_N58_NATIVE_ROOT_GC_INTENT))write_fail(78);
    return true;
}
#endif
static bool root_gc_publication(unsigned operation){
    if(!ln_n58_volume_raw_root_gc_begin(&work.native,&work.installation,&work.region,&work.maps,&work.context,operation))return false;
    work.first.root_gc_operation=operation;phase=R_ROOT_GC_PUBLISH;return true;
}
static bool root_gc_poll(void){
    if(phase==R_ROOT_GC_PUBLISH){
        if(ln_n58_volume_raw_root_gc_complete(&work.native,work.first.root_gc_sha256)){
            work.first.root_gc_verify=true;
            if(!root_gc_recover(false))write_fail(67);
        }else if(!ln_n58_volume_raw_root_gc_poll(&work.native))write_fail(67);
        return true;
    }
    if(phase==R_ROOT_GC_REBUILD){
        if(work.first.root_rebuild.active){
            if(!ln_n58_root_rebuild_poll(&work.first.root_rebuild,ln_time_us()))write_fail(67);
        }else if(!work.first.root_rebuild.complete||!root_gc_recover(true))write_fail(67);
        else work.first.root_gc_rebuilt=true;
        return true;
    }
    if(phase!=R_READY)return false;
    if(work.first.root_gc_verify){
        if(!equal(work.first.root_gc_sha256,work.region.scan.latest_digest,32)){write_fail(67);return true;}
        work.first.root_gc_verify=false;
        if(work.first.root_gc_operation==LN_N58_NATIVE_ROOT_GC_CLOSE){
            work.first.root_gc_rebuilt=false;work.first.root_gc_cycles++;
        }
    }
    if(work.first.root_gc_checked||work.region.scan.latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE)return false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    /* The executing OS must retain its exact ATTEMPT->HEALTHY handoff. The
     * installed recovery stage performs collection before that OS attempt. */
    if(os_started&&!relocation_collecting()){work.first.root_gc_checked=true;return false;}
#endif
    const struct ln_n58_recovery_root_scan *h=&work.region.scan;
    if(h->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT){
        unsigned victim=h->latest.state.victim,mask=victim<3u?7u&~(1u<<victim):0;
        if(!mask){write_fail(67);return true;}
        if((h->latest_mask&mask)!=mask||(h->latest_pristine_mask&mask)!=mask){
            if(!root_gc_publication(LN_N58_NATIVE_ROOT_GC_REPAIR))write_fail(67);
            return true;
        }
        if(work.first.root_gc_rebuilt){
            if(!root_gc_publication(LN_N58_NATIVE_ROOT_GC_CLOSE))write_fail(67);
            return true;
        }
        work.first.io=(struct ln_n58_wal_writer){.source=&work.source,.frozen=true};
        work.first.root_rebuild=(struct ln_n58_root_rebuild){0};
        if(!ln_n58_volume_raw_root_rebuild_bind(&work.source,&work.first.io,&work.native,&work.first.root_rebuild)||
           !ln_n58_root_rebuild_begin(&work.first.root_rebuild,&work.installation,&work.native,&work.region,
                &work.maps,&work.context,&work.first.io,root_gc_prefix,sizeof(root_gc_prefix),
                &work.first.root_rebuild_work,ln_time_us(),120000000u))write_fail(67);
        else phase=R_ROOT_GC_REBUILD;
        return true;
    }
    if(h->latest_mask!=7u||h->latest_pristine_mask!=7u){
        if(!ln_n58_recovery_activate())write_fail(67);
        return true;
    }
    /* Reserve two Boot publications (ATTEMPT and HEALTHY), including their
     * bounded attempts and the planner's following complete GC rotation. */
    unsigned minimum=13u;
#ifdef LN_N58_DRAIN_SHUTDOWN
    if(drain_requested&&drain_slots>minimum)minimum=drain_slots;
#endif
    bool collect=false;
    for(unsigned member=0;member<3;member++)if(h->free_pages[member]<minimum)collect=true;
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    if(drain_requested&&drain_slots&&!closed_gc_drain_budget(h,drain_slots))collect=true;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(relocation_collecting())collect=!relocation_budget();
#endif
    if(collect){
        if(work.first.root_gc_cycles>=3u||!root_gc_publication(LN_N58_NATIVE_ROOT_GC_INTENT))write_fail(67);
        return true;
    }
    work.first.root_gc_checked=true;return false;
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static void metadata_ecc_sample(const struct ln_n58_wal_reclaim *r){
    static uint32_t epoch,seen_samples[2],seen_bits[2],samples,bits;
    unsigned mode=r->data_mode?1u:0u;
    if(epoch!=r->epoch){epoch=r->epoch;for(unsigned n=0;n<2;n++)seen_samples[n]=seen_bits[n]=0;}
    if(r->prefix_corrected_samples==seen_samples[mode])return;
    if(r->prefix_corrected_samples<seen_samples[mode]||r->prefix_corrected_bits<seen_bits[mode])return;
    samples+=r->prefix_corrected_samples-seen_samples[mode];bits+=r->prefix_corrected_bits-seen_bits[mode];
    seen_samples[mode]=r->prefix_corrected_samples;seen_bits[mode]=r->prefix_corrected_bits;
    uint8_t wire[128]={0};static const uint8_t magic[8]={'L','N','N','4','E','C','C','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];ln_write_le32(wire+8,1);ln_write_le32(wire+12,128);
    for(unsigned n=0;n<32;n++){wire[16+n]=os_boot.image_header[36+n];wire[48+n]=work.region.scan.latest_digest[n];}
    const uint32_t values[]={os_boot.boot_generation,r->epoch,samples,bits,
        work.first.publication.reclaim_corrected_members,r->first_ce,r->first_row,
        r->first_member,r->first_index,r->data_mode};
    for(unsigned n=0;n<10;n++)ln_write_le32(wire+80+4*n,values[n]);
    ln_write_le32(wire+124,ln_crc32(wire,124));
    /* Observation only. Does not grant maintenance, write or erase authority. */
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xe40u);
    for(unsigned n=0;n<8;n++)saved[n]=0;for(unsigned n=8;n<128;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)saved[n]=wire[n];ln_arm1176_barrier();
}
static void metadata_background_fault(const uint32_t cursor[8]){
    if(!os_started)return;
    uint8_t wire[256]={0};static const uint8_t magic[8]={'L','N','N','4','M','B','F','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];ln_write_le32(wire+8,1);ln_write_le32(wire+12,256);
    for(unsigned n=0;n<32;n++){
        wire[16+n]=os_boot.image_header[36+n];wire[48+n]=os_boot.installation_id[n];
        wire[80+n]=work.region.scan.latest_digest[n];wire[128+n]=os_media_job.request[136+n];
    }
    ln_write_le64(wire+112,work.region.scan.latest.state.generation);
    ln_write_le32(wire+120,os_boot.boot_generation);ln_write_le32(wire+124,source_epoch);
    for(unsigned n=0;n<8;n++)ln_write_le32(wire+160+4*n,cursor[n]);
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata;
    uint32_t backend[4];ln_n58_volume_raw_write_diagnostics(backend);
    const uint32_t values[]={m->phase,m->error,m->active,m->paused,m->unsafe_latched,
        work.first.io.active,work.source.active,backend[0],backend[1],backend[2],backend[3],
        ln_n58_nand_dma_idle(),work.first.publication.epoch,work.first.io.consumed_epoch,m->complete};
    for(unsigned n=0;n<15;n++)ln_write_le32(wire+192+4*n,values[n]);
    ln_write_le32(wire+252,ln_crc32(wire,252));
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xd40u);
    for(unsigned n=0;n<8;n++)saved[n]=0;for(unsigned n=8;n<256;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)saved[n]=wire[n];ln_arm1176_barrier();
}
#else
static void metadata_ecc_sample(const struct ln_n58_wal_reclaim *r){(void)r;}
#endif
/* INITIAL ownership retains its original bounded metadata/close paths. The
 * separate ACTIVE service obtains a new lease before DATA/HEAD acknowledgements
 * and independently recovers between rotations; neither path enters Apple. */
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static bool group_census_begin(void){
    struct ln_n58_wal_publish *p=&work.first.publication;
    struct refill_inventory *c=&work.first.retained_inventory;
    if(!capture_merged_data()||!ln_n58_wal_baseline_decode(&p->policy,work.init,&NATIVE_WORK.pins,
           p->snapshot,p->lease.snapshot_bytes,&p->work->baseline,&group_write.baseline)||
       !equal(c->mapping,group_write.baseline.mapping_sha256,32))return false;
    struct ln_n58_wal_baseline *b=&group_write.baseline;
    promoted_census=(struct ln_n58_wal_data){0};
    if(!ln_n58_wal_data_begin(&promoted_census,b,&NATIVE_WORK.pins,work.init,b->overlay.wire,b->overlay.bytes,
            &work.source,source_epoch,NATIVE_WORK.index,c->slots,&NATIVE_WORK.data_work))return false;
    phase=R_MEDIA_GROUP_CENSUS;return true;
}
static bool group_census_adopt(void){
    struct refill_inventory *c=&work.first.retained_inventory;
    struct ln_n58_wal_data *d=&promoted_census;
    struct ln_n58_wal_publish *p=&work.first.publication;
    uint8_t sha[32];
    if(group_write.phase!=GROUP_ADOPT||c->epoch!=source_epoch||!os_media_job.active||os_media_job.goal!=1u||
       work.native.epoch!=source_epoch||d->epoch!=source_epoch||d->base!=&group_write.baseline||
       d->init!=work.init||d->pins!=&NATIVE_WORK.pins||d->entry!=NATIVE_WORK.index||d->work!=&NATIVE_WORK.data_work||
       d->source!=&work.source||d->overlay.units>80u||d->slots!=c->slots||d->slots!=128u*d->overlay.units||
       d->next!=d->slots||d->committed!=c->committed||!equal(d->entry,c->index,d->slots*sizeof(*d->entry))||
       !equal(d->base_sha256,c->snapshot,32)||!equal(c->snapshot,p->lease.snapshot_sha256,32)||
       !equal(c->lease,p->lease_sha256,32)||!equal(c->mapping,d->base->mapping_sha256,32)||
       !refill_watermarks(d,c))return false;
    base_retirement_digest(c,sizeof(*c),sha);if(!equal(sha,work.first.retained_sha256,32))return false;
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),sha);if(!equal(sha,c->request,32))return false;
    base_retirement_digest(d->pins,sizeof(*d->pins),sha);if(!equal(sha,c->pins,32))return false;
    if(d->retained_pages)d->retained_verified_epoch=source_epoch;
    if(!ln_n58_wal_data_finish(d,source_epoch)||!media_head_floor())return false;
    /* A released bank may already be physically FF while the durable BASE
     * still fences all 128 rows. Count only proven blank groups when deciding
     * whether the allocator actually needs any additional erases. */
    uint32_t blank[3]={0};
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit unit;
        if(!ln_n58_wal_data_allocator_unit(d,n,&unit))return false;
        if(!equal(&unit,d->unit+n,sizeof(unit))){
            if(unit.append||unit.phase!=LN_N58_WAL_DATA_ERASE||d->physical_high_water[n])return false;
            blank[n/32u]|=1u<<(n%32u);
        }
    }
    if(!ln_n58_volume_raw_finish_merge(&work.native,p,&work.first.media_merge,d))return false;
    source_epoch=work.source.epoch;
    d->epoch=source_epoch;if(d->retained_pages)d->retained_verified_epoch=source_epoch;
    NATIVE_WORK.data=*d;work.native.epoch=NATIVE_WORK.leases.epoch=source_epoch;
    /* The live inventory retains its original seal. Only the private census
     * staging object is reused to estimate capacity after settlement. */
    for(unsigned n=0;n<d->overlay.units;n++)if(blank[n/32u]&(1u<<(n%32u)))d->high_water[n]=0;
    group_write.reclaim=ln_n58_wal_io_census_pages(d)<media_head_floor();
    group_write.normalize_epoch=(group_write.reclaim||blank[0]||blank[1]||blank[2])?source_epoch:0;
    work.native.root_admission_epoch=work.region.scan.epoch;
    /* The predecessor lease census still describes the media before this
     * publication, as in ordinary publication and subsequent HEAD renewal. */
    if(!ln_n58_wal_publish_resume_merge(p)){write_fail(46);return true;}
    work.first.media_resume=true;phase=R_MEDIA_LEASE;return true;
}
static bool group_normalize_begin(void){
    struct ln_n58_wal_io *io=&work.first.media;struct ln_n58_wal_publish *p=&work.first.publication;
    if(!group_normalizing()||!p->adopted_merge||!recheck_owner(false)||
       !ln_n58_wal_io_open(io,&work.native,p,&work.first.media_work))return false;
    bool retained=capture_group_inventory(),blank=capture_blank_metadata();
    if(!ln_n58_volume_raw_group_normalize(io,&work.first.media_metadata,&work.first.media_data,&group_write.baseline)){
        if(!media_recover())return false;
        if(retained)work.first.retained_epoch=source_epoch;
        if(blank)blank_checkpoint_epoch=source_epoch;
        return true;
    }
    if(ln_n58_wal_io_write_pages(io)<media_head_floor())return media_recover();
    group_write.normalize_epoch=0;work.first.media_resume=false;phase=R_MEDIA_READY;return true;
}
static void media_group_recheck_poll(void);
static void group_census_poll(void){
    struct ln_n58_wal_data *d=&promoted_census;
    const struct refill_inventory *c=&work.first.retained_inventory;
    if(d->next<d->slots){
        unsigned unit=d->next/128u;
        if(unit>=80u){write_fail(49);return;}
        bool read=(c->weak[unit/32u]&(1u<<(unit%32u)))!=0;
        if(read?ln_n58_wal_data_step(d,source_epoch):ln_n58_wal_data_retain(d,source_epoch,c->index,c->physical[unit]))return;
        write_fail(49);return;
    }
    if(group_census_adopt())return;
    /* Refusal precedes role transfer. Finish or drop the read-only source
     * and reconstruct the durable merged namespace through normal recovery. */
    if(d->unsafe_latched||work.source.unsafe_latched||!ln_n58_nand_dma_idle()){write_fail(49);return;}
    if(d->active&&d->source==&work.source){d->active=false;work.source.active=false;}
    /* Only a successfully sealed census may supply the ordered evidence
     * for a cold remount. Its new Root/BASE/LEASE and DATA still rebind. */
    uint32_t blank[3],changed[3];
    bool retained=d->complete&&!d->error&&d->epoch==source_epoch&&c->epoch==source_epoch&&
        completed_refill_merge()&&ln_n58_wal_data_inventory_current(d)&&
        ln_n58_volume_raw_recheck_units(&work.native,&work.first.media_merge,false,blank,changed);
    if(!media_recover())write_fail(49);
    else if(retained)work.first.retained_epoch=source_epoch;
}
#endif
static bool write_poll(void){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(phase==R_MEDIA_GROUP_CENSUS){
        if(group_write.phase==GROUP_QUEUED)media_group_recheck_poll();else group_census_poll();
        return true;
    }
#endif
    if(root_gc_poll())return true;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(phase==R_READY&&os_health_requested&&!os_health_verified){
        if(os_health_published){
            const struct ln_n58_recovery_root *r=&work.region.scan.latest;
            if(!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!work.native.ready||
               !work.native.complete||work.native.error||work.native.unsafe_latched||
               r->state.boot.attempt_pending||r->state.boot.confirmed_slot!=os_boot.slot||
               r->state.boot.candidate_slot!=LINNET_BOOT_NO_SLOT||
               !equal(os_health_sha256,work.region.scan.latest_digest,32)){write_fail(63);return true;}
            os_health_verified=true;work.first.media_resume=true;
        }else if(!ln_n58_volume_raw_boot_healthy_begin(&work.native))write_fail(63);
        else phase=R_OS_HEALTHY;
        return true;
    }
    if(phase==R_OS_HEALTHY){
        if(ln_n58_volume_raw_boot_healthy_complete(&work.native,os_health_sha256)){
            if(source_epoch>=UINT32_MAX-1u||!ln_n58_volume_raw_source_close(&work.source)){write_fail(63);return true;}
            os_health_published=true;source_epoch++;
            if(!hardware()){unsafe=true;fail(2);return true;}
            next=found=0;phase=R_DISCOVER;return true;
        }
        if(!ln_n58_volume_raw_boot_healthy_poll(&work.native))write_fail(63);
        return true;
    }
#endif
    if(phase==R_BOOT_IMAGE){
        uint32_t now=ln_time_us();ln_n58_wal_io_poll(&work.first.media,now);
        ln_n58_wal_boot_poll(&work.first.boot,now);
        if(work.first.boot.phase==LN_N58_BOOT_FAILED){
            work.first.files_released=true;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
            /* Deterministic invalid contents in both readable slot files are
             * different from an I/O failure. The boot owner already drained
             * and abandoned FAT and has published no ATTEMPT. Recover a fresh
             * source lifetime and wait for Windows in the recovery kernel. */
            if(work.first.boot.error==5u&&!work.first.boot.valid_slots&&work.first.boot.selected&&
               !work.first.boot.active&&!work.first.boot.pending&&!work.first.boot.canceled&&
               !work.first.boot_published&&!work.first.boot_verified&&
               work.first.files.bound&&work.first.files.poisoned&&
               !work.first.files.pending&&!work.first.files.issued&&!unsafe){
                repair_hold=true;
                if(!media_recover()){write_fail(57);return true;}
                work.first.files=(struct ln_n58_wal_fat){0};
                work.first.system=(struct ln_n58_wal_files){0};
                work.first.boot=(struct ln_n58_wal_boot){0};
                work.first.files_released=work.first.media_requested=work.first.media_resume=false;
                return true;
            }
#endif
            write_fail(57);return true;
        }
        if(work.first.boot.complete){
            if(!ln_n58_wal_boot_retire(&work.first.boot)){write_fail(57);return true;}
            work.first.files_released=true;
            if(!media_recover()){write_fail(57);return true;}
            work.first.media_resume=false;
        }
        return true;
    }
    if(phase==R_READY&&work.first.boot.complete&&!work.first.boot_verified){
        if(work.first.boot_published){
            if(!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!work.native.ready||
               !work.native.complete||work.native.error||work.native.unsafe_latched||
               !equal(work.first.boot_sha256,work.region.scan.latest_digest,32))write_fail(58);
            else work.first.boot_verified=true;
        }else if(!ln_n58_volume_raw_boot_attempt_begin(&work.native,&work.first.boot))write_fail(57);
        else phase=R_BOOT_ATTEMPT;
        return true;
    }
    if(phase==R_BOOT_ATTEMPT){
        if(ln_n58_volume_raw_boot_attempt_complete(&work.native,&work.first.boot,work.first.boot_sha256)){
            if(source_epoch>=UINT32_MAX-1u||!ln_n58_volume_raw_source_close(&work.source)){write_fail(57);return true;}
            work.first.boot_published=true;
            source_epoch++;if(!hardware()){unsafe=true;fail(2);return true;}
            next=found=0;phase=R_DISCOVER;return true;
        }
        if(!ln_n58_volume_raw_boot_attempt_poll(&work.native,&work.first.boot))write_fail(57);
        return true;
    }
    if(phase==R_READY&&!work.first.reset_checked&&
       work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE){
        if(work.region.scan.latest.state.boot.attempt_pending){
            if(work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u){
                if(!ln_n58_recovery_activate())write_fail(55);
                return true;
            }
            work.first.reset_checked=true;
            if(!ln_n58_recovery_boot_reset())write_fail(55);
            return true;
        }
        work.first.reset_checked=true;
    }
    if(phase==R_MEDIA_READY&&work.first.reset_requested&&!work.first.reset_lease_ready){
        /* A new pristine lease precedes the independent namespace inventory
         * used for RESET. No stale/degraded group is a Root-change proof. */
        if(!media_recover()){write_fail(55);return true;}
        work.first.media_resume=false;work.first.reset_lease_ready=true;return true;
    }
    if(phase==R_READY&&work.first.reset_requested&&!work.first.reset_verified){
        if(work.first.reset_published){
            if(!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!work.native.ready||
               !work.native.complete||work.native.error||work.native.unsafe_latched||
               work.region.scan.latest.state.boot.attempt_pending||
               work.region.scan.latest.state.boot.candidate_slot!=LINNET_BOOT_NO_SLOT||
               !equal(work.first.reset_sha256,work.region.scan.latest_digest,32))write_fail(56);
            else{work.first.reset_verified=true;work.first.media_requested=false;}
        }else if(!work.first.reset_lease_ready||!ln_n58_volume_raw_boot_reset_begin(&work.native))write_fail(55);
        else phase=R_BOOT_RESET;
        return true;
    }
    if(phase==R_BOOT_RESET){
        if(ln_n58_volume_raw_boot_reset_complete(&work.native,work.first.reset_sha256)){
            if(source_epoch>=UINT32_MAX-1u||!ln_n58_volume_raw_source_close(&work.source)){
                write_fail(55);return true;
            }
            work.first.reset_published=true;
            source_epoch++;if(!hardware()){unsafe=true;fail(2);return true;}
            next=found=0;phase=R_DISCOVER;return true;
        }
        if(!ln_n58_volume_raw_boot_reset_poll(&work.native))write_fail(55);
        return true;
    }
    if(phase==R_SYSTEM_FILES){
        uint32_t now=ln_time_us();ln_n58_wal_io_poll(&work.first.media,now);
        ln_n58_wal_files_poll(&work.first.system,now);
        if(work.first.system.phase==LN_N58_FILES_FAILED){
            work.first.files_released=true;write_fail(54);return true;
        }
        if(work.first.system.complete){
            if(!work.first.install_requested){phase=R_MEDIA_READY;return true;}
            int32_t remaining=(int32_t)(work.first.install_deadline-now);
            if(remaining<=0){
                if(ln_n58_recovery_filesystem_drain())ln_fat32_abandon(&work.first.system.fat);
                work.first.system.complete=false;write_fail(54);return true;
            }
            if(work.first.system.selected!=work.first.install_slot){
                if(!ln_n58_wal_files_select_slot(&work.first.system,work.first.install_slot,now,(uint32_t)remaining)){
                    if(ln_n58_recovery_filesystem_drain())ln_fat32_abandon(&work.first.system.fat);
                    work.first.system.complete=false;write_fail(54);
                }
                return true;
            }
            phase=R_MEDIA_READY;
            if(!ln_n58_recovery_update_stage(work.first.install_slot,work.first.install_image,work.first.install_bytes,
                &work.first.system.fat,now,(uint32_t)remaining)){
                update_fault_capture(UPDATE_FAULT_BEGIN);
                if(ln_n58_recovery_filesystem_drain())ln_fat32_abandon(&work.first.system.fat);
                work.first.system.complete=false;write_fail(53);
            }
        }
        return true;
    }
    if(phase==R_UPDATE_FILE||(phase==R_MEDIA_READY&&work.first.update_stage.active)){
        phase=R_UPDATE_FILE;
        uint32_t now=ln_time_us();ln_n58_wal_io_poll(&work.first.media,now);
        ln_n58_wal_update_poll(&work.first.update_stage,now);
        if(work.first.update_stage.phase==LN_N58_UPDATE_DRAIN)update_fault_capture(UPDATE_FAULT_DRAIN);
        if(work.first.update_stage.phase==LN_N58_UPDATE_FAILED){
            work.first.files_released=true;write_fail(53);
        }else if(work.first.update_stage.complete){
            if(!ln_n58_wal_update_retire(&work.first.update_stage)){
                update_fault_capture(UPDATE_FAULT_RETIRE);write_fail(53);return true;
            }
            phase=R_MEDIA_READY;
            if(!ln_n58_recovery_update_publish(&work.first.update_stage))write_fail(51);
        }
        return true;
    }
    if(phase==R_READY&&work.first.update&&!work.first.update_verified){
        if(work.first.update_published){
            uint8_t digest[32];struct ln_sha256 hash;
            ln_sha256_init(&hash);ln_sha256_update(&hash,work.first.update->work->desired_root,4096);
            ln_sha256_finish(&hash,digest);
            if(!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!work.native.ready||
               !work.native.complete||work.native.error||work.native.unsafe_latched||
               !equal(digest,work.region.scan.latest_digest,32))write_fail(52);
            else work.first.update_verified=true;
        }else {
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            /* An ordinary OS lease can recover a corrected HEAD or an
             * unreadable obsolete metadata unit. OFFER requires a pristine
             * publication proof. Fold the durable slot write once through
             * the regular BASE publisher, which checks the source census
             * and retires eligible weak metadata, without replaying the file. */
            struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
            bool degraded=w->leases.selected.pristine!=7u||w->snapshot.pristine_mask!=7u||
                (w->heads.selected.generation&&w->heads.pristine!=7u)||
                !ln_n58_wal_unreadable_retired(&w->policy,&w->leases.selected.lease,w->leases.unreadable)||
                !ln_n58_wal_unreadable_retired(&w->policy,&w->leases.selected.lease,w->heads.unreadable);
            if(degraded&&!work.first.update_checkpointed&&
               equal(work.first.update->root_sha256,work.region.scan.latest_digest,32)){
                work.first.update_checkpointed=true;
                work.first.media_cleanup_round=false;
                work.first.media_evacuated=false;
                work.first.media_fold_recovered=false;
                if(!media_begin()&&phase!=R_FAILED)write_fail(51);
                return true;
            }
#endif
            if(!ln_n58_volume_raw_update_begin(&work.native,work.first.update))write_fail(51);
            else phase=R_UPDATE_ROOT;
        }
        return true;
    }
    if(phase==R_UPDATE_ROOT){
        if(ln_n58_volume_raw_update_complete(&work.native,work.first.update)){
            if(source_epoch>=UINT32_MAX-1u||!ln_n58_volume_raw_source_close(&work.source)){
                write_fail(51);return true;
            }
            work.first.update_published=true;
            source_epoch++;if(!hardware()){unsafe=true;fail(2);return true;}
            next=found=0;phase=R_DISCOVER;return true;
        }
        if(!ln_n58_volume_raw_update_poll(&work.native,work.first.update))write_fail(51);
        return true;
    }
    if(phase==R_READY&&work.first.media_resume){
        if(!media_begin()){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            if(os_media_job.merge_recovery_pending)merge_failure(1u,LN_N58_MERGE_EMPTY);
            else
#endif
            write_fail(48);
        }
        return true;
    }
    if(phase==R_MEDIA_MERGE_COPY){
        uint32_t now=ln_time_us();
        if(work.first.media_merge.active){
            uint32_t prior=work.first.media_merge.phase;
            if(!ln_n58_wal_merge_copy_poll(&work.first.media_merge,now)){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
                if(recover_merge_blank(prior))return true;
#endif
                merge_failure(1u,prior);
            }
            return true;
        }
        if(!ln_n58_wal_merge_copy_prepared(&work.first.media_merge)){
            merge_failure(2u,work.first.media_merge.phase);return true;
        }
        if(!ln_n58_wal_publish_merge_begin(&work.first.publication,&NATIVE_WORK.leases,
                &NATIVE_WORK.heads,&work.first.media_merge,publication_snapshot,
                sizeof(publication_snapshot),&work.first.publish_work,now)){
            merge_failure(3u,work.first.media_merge.phase);return true;
        }
        work.first.media_merge_requested=false;phase=R_MEDIA_MERGE_PUBLISH;return true;
    }
    if(phase==R_MEDIA_MERGE_PUBLISH){
        if(work.first.publication.active){
            uint32_t prior=work.first.publication.phase;
            if(!ln_n58_wal_publish_step(&work.first.publication,source_epoch)){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
                if(group_write.phase!=GROUP_PROGRAM&&base_retirement_capture()){
                    /* No new LEASE exists. Recover the old namespace; its
                     * fresh DATA census will include the orphaned copy. */
                    work.first.media_cleanup_round=work.first.media_fold_recovered=false;
                    if(media_recover())return true;
                }
#endif
                merge_failure(4u,prior);
            }
            return true;
        }
        if(!work.first.publication.complete||!work.first.publication.baseline_merged){
            merge_failure(5u,work.first.publication.phase);return true;
        }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(group_write.phase==GROUP_PROGRAM){
            const struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
            if(m->logical!=group_write.logical||m->target!=group_write.target||
               !merged_base_handoff(&work.first.publication)||
               !ln_n58_wal_merge_replacement_verified(m,group_write.sha)){
                merge_failure(5u,m->phase);return true;
            }
            group_write.sequence=m->sequence;
            group_write.phase=GROUP_ADOPT;
        }
#endif
        /* The old DATA index cannot be used for reclaim or normal IO. Retire
         * the closed-copy grant and recover the exact new BASE under a higher
         * source epoch before the ordinary new lease/reclamation sequence. */
        work.first.media_cleanup_round=false;
        work.first.media_fold_recovered=false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(os_media_job.active&&!os_media_job.goal)os_media_job.drain_merge_pending=true;
#endif
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(group_write.phase==GROUP_ADOPT&&group_census_begin())return true;
#endif
        if(!refill_recover())merge_failure(6u,work.first.media_merge.phase);
        return true;
    }
    if(phase==R_MEDIA_LEASE){
        if(work.first.publication.active){
            if(!ln_n58_wal_publish_step(&work.first.publication,source_epoch)){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
                if(base_retirement_capture()&&media_recover())return true;
#endif
                write_fail(46);
            }
            return true;
        }
#ifdef LINNET_N58_RAM_QUARANTINE
        /* This owner never enters reclamation. Publish, retire the writer,
         * then cold reconstruct the complete namespace before reporting. */
        if(!maintenance_retirement_recover())write_fail(72);
        return true;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(work.first.update_checkpointed&&work.first.update){
            /* Adopt the independently read BASE before OFFER. The slot write
             * was already flushed, so no free-space reclaim or media reopen
             * belongs to this checkpoint. */
            if(!work.first.publication.complete||work.first.publication.verified_leases!=7u||
               !media_recover())write_fail(51);
            work.first.media_resume=false;
            return true;
        }
#endif
        if(!work.first.publication.complete||
           !ln_n58_wal_reclaim_begin(&work.first.media_metadata,&work.first.publication,
                &NATIVE_WORK.leases,&work.first.media_reclaim_work)){
            write_fail(46);return true;
        }
        if(work.first.media_warm){
            /* The new BASE/lease is already pristine on all three members
             * and idle. Reclaim superseded metadata alongside later writes.
             * DATA was neither erased nor remapped during this handoff. */
            if(!ln_n58_wal_reclaim_pause(&work.first.media_metadata)||
               !ln_n58_wal_io_open(&work.first.media,&work.native,&work.first.publication,&work.first.media_work)||
               !ln_n58_wal_io_write_pages(&work.first.media)){write_fail(46);return true;}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
            if(fat_rotation_pages&&fat_rotation_pages>ln_n58_wal_io_write_pages(&work.first.media)){write_fail(46);return true;}
            fat_rotation_pages=0;
#endif
            work.first.media_warm=false;work.first.metadata_steps=0;phase=R_MEDIA_READY;return true;
        }
        phase=R_MEDIA_RECLAIM;return true;
    }
    if(phase==R_MEDIA_RECLAIM){
        if(work.first.media_metadata.active){
            if(!ln_n58_wal_reclaim_step(&work.first.media_metadata,source_epoch))write_fail(48);
            metadata_ecc_sample(&work.first.media_metadata);
            return true;
        }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(work.first.publication.adopted_merge){
            const struct ln_n58_wal_reclaim *r=&work.first.media_metadata;
            if(group_write.phase!=GROUP_ADOPT||!os_media_job.active||!r->complete||r->active||r->paused||
               r->live!=&work.first.publication||r->epoch!=source_epoch||r->error||r->unsafe_latched||
               r->phase!=LN_N58_WAL_RECLAIM_DONE||r->erased!=r->verified){write_fail(49);return true;}
            if(group_normalizing()){
                if(group_write.reclaim){
                    if(!recheck_owner(false)||!ln_n58_wal_reclaim_group_data_begin(&work.first.media_data,
                            &work.first.publication,r,&work.first.media_reclaim_work)){write_fail(49);return true;}
                    phase=R_MEDIA_DATA_RECLAIM;return true;
                }
                if(!group_normalize_begin())write_fail(49);
                return true;
            }
            if(!ln_n58_wal_io_open(&work.first.media,&work.native,&work.first.publication,&work.first.media_work)||
               ln_n58_wal_io_write_pages(&work.first.media)<media_head_floor()){
                write_fail(49);return true;
            }
            work.first.media_resume=false;phase=R_MEDIA_READY;return true;
        }
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#ifdef LINNET_IMAGE_OS
        if(group_normalizing()){
            uint32_t blank[3],changed[3];
            bool folded=recheck_owner(false)&&ln_n58_volume_raw_recheck_units(&work.native,0,true,blank,changed)&&
                !(changed[0]|changed[1]|changed[2])&&ln_n58_wal_io_open_folded(&work.first.media,&work.native,
                    &work.first.publication,&work.first.media_work,&group_write.baseline,0);
            if(folded&&ln_n58_wal_io_write_pages(&work.first.media)>=media_head_floor()){
                work.first.media_resume=false;phase=R_MEDIA_READY;return true;
            }
            bool retained=folded&&capture_group_inventory();
            if(!media_recover())write_fail(49);
            else if(retained)work.first.retained_epoch=source_epoch;
            return true;
        }
#endif
        if(!foreground_data_current()){write_fail(49);return true;}
#endif
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        const struct ln_n58_wal_reclaim *meta=&work.first.media_metadata;
        if(group_write.phase==GROUP_ADOPT&&os_media_job.goal==1u&&refill_request_current(false)&&
           !work.native.root_admission_epoch&&!fat_rotation_pages&&meta->live==&work.first.publication&&
           meta->epoch==source_epoch&&meta->complete&&!meta->active&&!meta->paused&&!meta->error&&
           !meta->unsafe_latched&&meta->phase==LN_N58_WAL_RECLAIM_DONE&&!meta->data_mode&&meta->verified==meta->erased){
            uint32_t blank[3],changed[3];
            if(ln_n58_volume_raw_recheck_units(&work.native,0,true,blank,changed)&&
               !(changed[0]|changed[1]|changed[2])&&
               ln_n58_wal_io_open_folded(&work.first.media,&work.native,&work.first.publication,
                   &work.first.media_work,&group_write.baseline,media_head_floor())){
                work.first.media_resume=false;phase=R_MEDIA_READY;return true;
            }
        }
#endif
        if(!work.first.media_metadata.complete||
           !ln_n58_wal_reclaim_data_begin(&work.first.media_data,&work.first.publication,&work.first.media_reclaim_work)){
            write_fail(48);return true;
        }
        phase=R_MEDIA_DATA_RECLAIM;return true;
    }
    if(phase==R_MEDIA_DATA_RECLAIM){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#ifdef LINNET_IMAGE_OS
        if(group_normalizing()&&work.first.publication.adopted_merge){
            struct ln_n58_wal_reclaim *r=&work.first.media_data;
            if(r->live!=&work.first.publication||r->epoch!=source_epoch||!r->data_mode){write_fail(49);return true;}
            if(r->active){
                if(!ln_n58_wal_reclaim_step(r,source_epoch))write_fail(49);
                metadata_ecc_sample(r);
            }else if(!r->complete||!group_normalize_begin())write_fail(49);
            return true;
        }
#endif
        /* This qualified shortcut owns an empty DATA victim set. Refuse an
         * unexpected victim or armed ERASE before calling the reclaimer. */
        if(os_media_job.foreground_epoch||(os_media_job.active&&work.native.root_admission_epoch)){
            const struct ln_n58_wal_reclaim *r=&work.first.media_data;
            if(!os_media_job.foreground_epoch||os_media_job.foreground_epoch!=source_epoch||
               !work.native.root_admission_epoch||r->epoch!=source_epoch||
               r->victims[0]||r->victims[1]||r->victims[2]||r->erased||r->verified||
               r->phase==LN_N58_WAL_RECLAIM_ERASE||r->phase==LN_N58_WAL_RECLAIM_FF||
               (!r->active&&!foreground_data_current())){write_fail(49);return true;}
        }
#endif
        if(work.first.media_data.active){
            if(!ln_n58_wal_reclaim_step(&work.first.media_data,source_epoch))write_fail(49);
            metadata_ecc_sample(&work.first.media_data);
            return true;
        }
        if(!work.first.media_data.complete){write_fail(49);return true;}
        if(work.first.media_data.erased){
            /* FF readback alone cannot lower the allocator high water. A new
             * full inventory and all3 BASE/lease must durably record its reset. */
            work.first.media_fold_recovered=false;
            if(work.first.media_cleanup_round||!refill_recover()){write_fail(49);return true;}
            work.first.media_cleanup_round=true;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            if(os_media_job.active&&os_media_job.started&&os_media_job.result==1u&&os_media_job.goal)
                os_media_job.merge_probe_epoch=source_epoch;
#endif
            return true;
        }
        if(!work.first.media_fold_recovered&&
           ln_n58_wal_data_merge_needs_fold_recovery(&NATIVE_WORK.data)){
            /* The new all3 BASE durably normalized reclaimed empty units, but
             * this census still owns the prior append limits. Adopt the new
             * BASE through one fresh recovery; never clear limits in place.
             * Only a new erase, evacuation or merge rearms this bounded pass. */
            struct ln_n58_wal_publish *p=&work.first.publication;
            if(p->active||!p->complete||p->error||p->unsafe_latched||p->baseline_merged||
               p->epoch!=source_epoch||p->data!=&NATIVE_WORK.data||
               p->writer!=&work.first.io||p->verified_leases!=7u||!p->parts||
               p->verified_base[0]!=p->parts||p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
               work.first.media_metadata.active||!work.first.media_metadata.complete||
               work.first.media_metadata.error||work.first.media_metadata.unsafe_latched||
               work.first.media_data.error||work.first.media_data.unsafe_latched){write_fail(64);return true;}
            work.first.media_fold_recovered=true;
            if(!refill_recover())write_fail(64);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            else if(os_media_job.active&&os_media_job.started&&os_media_job.result==1u&&os_media_job.goal)
                os_media_job.merge_probe_epoch=source_epoch;
#endif
            return true;
        }
        if(!ln_n58_wal_io_open(&work.first.media,&work.native,&work.first.publication,&work.first.media_work)){
            write_fail(46);return true;
        }
        unsigned required=1u;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(fat_rotation_pages)required=fat_rotation_pages;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(os_media_job.active)required=os_media_job.goal;
#endif
        bool shortfall=ln_n58_wal_io_data_pages(&work.first.media)<required;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        bool draining=os_media_job.active&&!os_media_job.goal;
        if(draining){
            unsigned remaining=NATIVE_WORK.data.committed+NATIVE_WORK.data.base->logs;
            if(os_media_job.drain_merge_pending){
                if(remaining>=os_media_job.drain_remaining){write_fail(72);return true;}
                os_media_job.drain_remaining=remaining;os_media_job.drain_merge_pending=false;
            }else{
                /* A private scatter HEAD retires its writer without adopting
                 * the new DATA index. BEGIN can therefore retain the count
                 * from before that commit. Only this recovered inventory is
                 * the baseline for the next independently recovered merge. */
                os_media_job.drain_remaining=remaining;
            }
            shortfall=remaining!=0;
        }
#elif defined(LN_N58_DRAIN_SHUTDOWN)
        const bool draining=drain_requested;
        if(draining){
            unsigned remaining=NATIVE_WORK.data.committed+NATIVE_WORK.data.base->logs;
            if(drain_remaining&&remaining>=drain_remaining){write_fail(72);return true;}
            drain_remaining=remaining;
            shortfall=remaining!=0;
        }
#else
        const bool draining=false;
#endif
        bool fragmented=shortfall&&!draining&&!work.first.media_evacuated&&media_fragmented();
        work.first.media_merge_before_evacuation=fragmented&&media_productive_merge();
        if(fragmented&&!work.first.media_merge_before_evacuation){
            if(!ln_n58_wal_evacuate_begin(&work.first.media_evacuation,&work.first.publication,
                &work.first.media_evacuation_work)){write_fail(50);return true;}
            work.first.media_evacuated=true;phase=R_MEDIA_EVACUATE;return true;
        }
        if(shortfall&&NATIVE_WORK.data.overlay.units>=8u){
            unsigned logical,target;bool preserve;
            if(!media_merge_choose(&logical,&target,&preserve)){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
                if(os_media_job.active&&ln_n58_wal_io_data_pages(&work.first.media)){
                    os_media_job.result=3u;
                    work.first.media_resume=false;phase=R_MEDIA_READY;return true;
                }
#endif
                write_fail(64);return true;
            }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            if(os_media_job.active&&++os_media_job.rounds>80u&&os_media_job.goal){write_fail(72);return true;}
#endif
            /* Selection here is eligibility only. Both choices are derived
             * again after retiring this lease and a fresh full recovery. */
            work.first.media_merge_requested=true;
            if(!refill_recover())write_fail(64);
            return true;
        }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(fat_rotation_pages&&fat_rotation_pages>ln_n58_wal_io_write_pages(&work.first.media)){write_fail(46);return true;}
        fat_rotation_pages=0;
#endif
        work.first.media_resume=false;phase=R_MEDIA_READY;return true;
    }
    if(phase==R_MEDIA_EVACUATE){
        if(work.first.media_evacuation.active){
            if(!ln_n58_wal_evacuate_step(&work.first.media_evacuation,source_epoch))write_fail(50);
            return true;
        }
        if(!work.first.media_evacuation.complete){write_fail(50);return true;}
        /* A committed evacuation changes DATA membership. Its new census may
         * reclaim the evacuated victim once, independently of an earlier
         * erase/census pass; an unchanged internal retry keeps the guard. */
        work.first.media_cleanup_round=false;
        work.first.media_fold_recovered=false;
        if(!refill_recover()){write_fail(50);return true;}
        return true;
    }
    if(phase==R_MEDIA_READY){
        /* At most one physical operation per poll. Reserve enough polls per
         * accepted write for every selected victim and the bounded four-sample
         * prefix proof, across the actual minimum available HEAD slots. An idle
         * USB bus retires the work sooner. */
        if(work.first.media_metadata.paused&&!work.first.media.mutating&&!work.first.media.pending&&
           (!work.first.media.busy||(work.first.media.op==LN_N58_WAL_IO_WRITE&&work.first.metadata_steps<ln_n58_wal_reclaim_write_budget(&work.first.media_metadata)))){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            const struct ln_n58_wal_reclaim *m=&work.first.media_metadata;
            const uint32_t cursor[]={m->epoch,m->phase,m->member,m->index,m->victim,m->page,m->erased,m->verified};
#endif
            bool advanced=ln_n58_wal_reclaim_background_step(&work.first.media_metadata);
            metadata_ecc_sample(&work.first.media_metadata);
            if(!advanced){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
                metadata_background_fault(cursor);
#endif
                write_fail(48);
            }else if(work.first.media.busy)work.first.metadata_steps++;
            return true;
        }
        work.first.metadata_steps=0;
        ln_n58_wal_io_poll(&work.first.media,ln_time_us());
        if(work.first.media.fenced)write_fail(47);
        return true;
    }
    if(phase==R_ACTIVATING){
        if(ln_n58_volume_raw_activate_complete(&work.native)){
            if(source_epoch>=UINT32_MAX-1u||!ln_n58_volume_raw_source_close(&work.source)){
                write_fail(45);return true;
            }
            work.first.activated=true;work.first.verified=work.first.round=false;
            source_epoch++;if(!hardware()){unsafe=true;fail(2);return true;}
            next=found=0;phase=R_DISCOVER;return true;
        }
        if(!ln_n58_volume_raw_activate_poll(&work.native))write_fail(45);
        return true;
    }
    if(capture_poll())return true;
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    if(repair_poll())return true;
    if(phase==R_POOL_DISSOLVE){
        if(work.first.pool.active){if(!ln_n58_initial_pool_step(&work.first.pool,source_epoch))write_fail(28);return true;}
        if(!work.first.pool.complete||!ln_n58_volume_raw_writer_unbind(&work.first.io)||
           !ln_n58_wal_mount_begin(&work.native,&work.region.scan,work.init,work.map,work.reference.bytes,&work.source,w)){
            write_fail(28);return true;
        }
        phase=R_POOL_MOUNT;return true;
    }
    if(phase==R_POOL_MOUNT){
        if(work.native.active){if(!ln_n58_wal_mount_poll(&work.native,source_epoch))write_fail(29);return true;}
        if(!ln_n58_volume_initial_close_begin(&work.native)){write_fail(29);return true;}
        work.first.strict_audit=true;phase=R_ROLLBACK_AUDIT;return true;
    }
    if(phase==R_CLOSE_ROOT){
        struct ln_n58_wal_writer *io=&work.first.io;
        enum ln_n58_recovery_read_result result=work.first.close_member<3u?
            ln_n58_volume_raw_initial_close_member(io,work.first.close_member):io->idle(work.source.context);
        if(result!=LN_N58_RECOVERY_READ_IDLE||!io->active||!work.source.active||
           io->unsafe_latched||work.source.unsafe_latched||!ln_n58_nand_dma_idle()){
            if(result!=LN_N58_RECOVERY_READ_FAILED)unsafe=true;
            write_fail(30);return true;
        }
        if(work.first.close_member<3u){work.first.close_member++;return true;}
        io->active=work.source.active=false;
        if(!ln_n58_volume_raw_writer_unbind(io)||!ln_n58_volume_raw_source_close(&work.source)||
           source_epoch>=UINT32_MAX-1u){write_fail(30);return true;}
        source_epoch++;work.first.round=work.first.close_round=false;work.first.verify_close=true;
        if(!hardware()){unsafe=true;fail(2);return true;}
        next=found=0;phase=R_DISCOVER;return true;
    }
    if(phase==R_ROLLBACK_READY&&work.first.close_requested){
        uint32_t epoch=ln_n58_volume_initial_epoch();
        if(!epoch||!pristine_initial()||
           !ln_n58_recovery_installation_image(&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
                work.installation.recovery_bytes,&work.image)||
           !ln_n58_volume_initial_release(epoch,w->blob,work.first.baseline_bytes)||source_epoch>=UINT32_MAX-1u){
            write_fail(27);return true;
        }
        for(unsigned n=0;n<32;n++)work.first.root_sha256[n]=work.region.scan.latest_digest[n];
        work.first.close_round=true;source_epoch++;
        if(!hardware()){unsafe=true;fail(2);return true;}
        next=found=0;phase=R_DISCOVER;return true;
    }
    if(phase==R_FIRST_READY&&work.first.rollback_requested){
        if(!pristine_initial()||!ln_n58_volume_initial_rollback_begin(&work.native)){write_fail(23);return true;}
        phase=R_ROLLBACK_AUDIT;return true;
    }
    if(phase==R_ROLLBACK_AUDIT){
        ln_n58_volume_poll();
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return true;}
        uint32_t epoch=ln_n58_volume_initial_epoch();
        if(!epoch){
            extern void ln_n58_volume_status(uint8_t out[64]);uint8_t status[64];ln_n58_volume_status(status);
            if(ln_read_le32(status+8)==6u||ln_read_le32(status+12))write_fail(24);
            return true;
        }
        unsigned bytes=ln_n58_volume_initial_checkpoint(epoch,&w->policy,work.init,&w->pins,
            &w->baseline_work,w->blob,sizeof(w->blob));
        if(!bytes){write_fail(24);return true;}
        work.first.baseline_bytes=bytes;ln_n58_filesystem_abort();phase=R_ROLLBACK_FAT;return true;
    }
    if(phase==R_ROLLBACK_FAT||phase==R_ROLLBACK_IMAGE){
        if(!ln_n58_volume_initial_epoch()||!ln_n58_nand_dma_idle()){write_fail(25);return true;}
        ln_n58_filesystem_poll();uint8_t status[64];
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return true;}
        if(phase==R_ROLLBACK_FAT){
            ln_n58_filesystem_status(status);
            if(ln_read_le32(status+8)==10u||ln_read_le32(status+12)){write_fail(25);return true;}
            if(ln_read_le32(status+8)==9u){
                if(!ln_n58_filesystem_media_matches(work.region.scan.latest.state.media_first_page,work.region.scan.latest.state.media_pages)||
                   !ln_n58_filesystem_image_request(1u)){write_fail(25);return true;}
                phase=R_ROLLBACK_IMAGE;
            }
        }else{
            ln_n58_filesystem_image_status(status);
            if(ln_read_le32(status+8)==6u||ln_read_le32(status+12)){write_fail(26);return true;}
            if(ln_read_le32(status+8)==5u){
                if(ln_read_le32(status+20)!=work.installation.recovery_bytes||
                   !ln_n58_recovery_installation_image(&work.installation,(const uint8_t *)(uintptr_t)0x08800000u,
                       work.installation.recovery_bytes,&work.image)){write_fail(26);return true;}
                /* Keep the mapper and pins retained. Pool dissolution and all3
                 * CLOSED publication still precede any ownership release. */
                phase=R_ROLLBACK_READY;
                if(work.first.strict_audit)work.first.pool_proved=true;
            }
        }
        return true;
    }
    if(phase==R_INITIAL_BASE){
        uint32_t epoch=ln_n58_volume_initial_epoch();
        if(!epoch||!pristine_initial()){write_fail(13);return true;}
        if(!work.first.reference_bytes){
            unsigned bytes=ln_n58_volume_initial_checkpoint(epoch,&w->policy,work.init,&w->pins,
                &w->baseline_work,w->blob,sizeof(w->blob));
            unsigned count=ln_n58_volume_initial_reference_count(epoch);
            if(!bytes||!count||count>108u||bytes>sizeof(publication_snapshot)||
               count*4112u>sizeof(publication_snapshot)-bytes){write_fail(14);return true;}
            work.first.reference_bytes=bytes;work.first.reference_count=count;return true;
        }
        if(work.first.reference_index<work.first.reference_count){
            uint8_t *record=publication_snapshot+work.first.reference_bytes-4u+4112u*work.first.reference_index;
            if(!ln_n58_volume_initial_reference_read(epoch,work.first.reference_index,record)){write_fail(14);return true;}
            work.first.reference_index++;return true;
        }
        unsigned bytes=ln_n58_volume_initial_references_finish(epoch,&w->policy,work.init,&w->pins,
            &w->baseline_work,publication_snapshot,sizeof(publication_snapshot));
        if(!bytes||!ln_n58_volume_initial_release(epoch,w->blob,bytes)||source_epoch>=UINT32_MAX-1u){write_fail(14);return true;}
        work.first.baseline_bytes=bytes;
        for(unsigned n=0;n<32;n++)work.first.root_sha256[n]=work.region.scan.latest_digest[n];
        work.first.round=true;source_epoch++;
        if(!hardware()){unsafe=true;fail(2);return true;}
        next=found=0;phase=R_DISCOVER;return true;
    }
    if(phase==R_LEASE_SCAN){
        if(next==w->policy.units*128u){
            if(!ln_n58_wal_scan_finish(&w->leases,source_epoch)||
               (w->leases.result!=LN_N58_WAL_SCAN_EMPTY&&w->leases.result!=LN_N58_WAL_SCAN_ORPHANS)||
               !ln_n58_wal_data_begin(&w->data,&w->baseline,&w->pins,work.init,w->baseline.overlay.wire,
                    w->baseline.overlay.bytes,&work.source,source_epoch,w->index,w->baseline.overlay.units*128u,&w->data_work)){
                write_fail(15);return true;
            }
            phase=R_DATA_SCAN;return true;
        }
        unsigned unit=next/128u,page=next%128u;
        const struct ln_n58_wal_unit *u=w->policy.unit+unit;
        if(!read_page(u->ce,(uint32_t)u->block*128u+page))return true;
        unsigned bits=0;
        enum ln_n58_wal_media_kind kind=ln_n58_wal_media_decode(work.raw,work.hardware.physical_bytes,
            work.region.scan.latest.state.parity[u->ce],w->decoded,&bits);
        if(kind==LN_N58_WAL_MEDIA_UNREADABLE){write_fail(15);return true;}
        enum ln_n58_wal_page status=kind==LN_N58_WAL_MEDIA_FF?LN_N58_WAL_RAW_FF:
            kind==LN_N58_WAL_MEDIA_LEASE?(bits?LN_N58_WAL_CORRECTED:LN_N58_WAL_PRISTINE):LN_N58_WAL_OTHER;
        corrected+=bits;
        if(!ln_n58_wal_scan_page(&w->leases,source_epoch,unit,page,status,w->decoded)){write_fail(15);return true;}
        next++;return true;
    }
    if(phase==R_DATA_SCAN){
        if(w->data.next<w->data.slots){if(!ln_n58_wal_data_step(&w->data,source_epoch))write_fail(16);return true;}
        if(!ln_n58_wal_data_finish(&w->data,source_epoch)){write_fail(16);return true;}
        work.first.io=(struct ln_n58_wal_writer){.source=&work.source,.frozen=true};
        if(!ln_n58_volume_raw_writer_bind(&work.source,&work.first.io,&work.region.scan,work.init,work.map,work.reference.bytes)||
           !ln_n58_wal_publish_begin(&work.first.publication,&w->leases,0,&w->data,&work.first.io,
                publication_snapshot,sizeof(publication_snapshot),&work.first.publish_work)){write_fail(17);return true;}
        phase=R_FIRST_LEASE;return true;
    }
    if(phase==R_FIRST_LEASE){
        if(work.first.publication.active){if(!ln_n58_wal_publish_step(&work.first.publication,source_epoch))write_fail(18);return true;}
        if(!work.first.publication.complete||!ln_n58_volume_raw_writer_unbind(&work.first.io)||
           !ln_n58_wal_mount_begin(&work.native,&work.region.scan,work.init,work.map,work.reference.bytes,&work.source,w)){
            write_fail(19);return true;
        }
        phase=R_VERIFY_LEASE;return true;
    }
    if(phase==R_VERIFY_LEASE){
        if(work.native.active){if(!ln_n58_wal_mount_poll(&work.native,source_epoch))write_fail(20);return true;}
        if(!work.native.ready||!work.native.complete||w->data.committed||w->heads.selected.generation||
           w->leases.selected.lease.number!=work.first.publication.lease.number||
           !equal(w->leases.selected.sha256,work.first.publication.lease_sha256,32)){
            write_fail(20);return true;
        }
        work.first.verified=true;phase=R_FIRST_READY;return true;
    }
    return false;
}
#endif
#if defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) && defined(LINNET_IMAGE_BOOT)
#include "drain_controller.inc"
#endif
static void poll(void){
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    if(closed_gc_poll())return;
#endif
#if defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) && defined(LINNET_IMAGE_BOOT)
    if(drain_controller_poll())return;
#endif
#ifdef LINNET_N58_RAM_MAINTENANCE
    if(phase==R_MAINTENANCE_CONTROL){maintenance_control_poll();return;}
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(phase==R_OS_RECOVERY_IMAGE){os_recovery_poll();return;}
#endif
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(write_poll())return;
#endif
    if(phase==R_DISCOVER){
        if(next==512u){
            if(!found||!ln_n58_recovery_region_begin(&work.region,&work.membership,source_epoch,work.projection)){fail(4);return;}
            next=0;phase=R_REGION;return;
        }
        unsigned ce=next/128u,row=next%128u;next++;
        if(!read_page(ce,row))return;
        if(ff(work.raw,work.hardware.physical_bytes))return;
        int bits=ln_n58_boot_page_decode(work.raw,work.hardware.physical_bytes,true,work.logical);
        if(bits<0)return;corrected+=(unsigned)bits;
        if(!discover_root(ce,row,false))fail(5);
    }else if(phase==R_REGION){
        if(next==512u){
            if(!found){fail(4);return;}
            if(!ln_n58_recovery_region_finish(&work.region,source_epoch)||!(work.region.prefix_good&1u)||
               !(work.region.prefix_good&14u)||work.region.primary_tail_bad){fail(6);return;}
            const struct ln_n58_recovery_root *r=&work.region.scan.latest;
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
            if((work.first.closed_gc_requested||work.first.closed_gc_verify||work.first.closed_gc_rebuilt)&&
               (r->native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||
                !equal(work.region.scan.latest_digest,work.first.closed_gc_expected,32))){write_fail(78);return;}
#endif
#ifdef LN_N58_DRAIN_SHUTDOWN
            if(recovery_update_running){
                if(!paired_recovery_root_admitted()){fail(1);return;}
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
                recovery_update_drain_pending=false;
#endif
            }
#endif
#ifdef LINNET_N58_RAM_QUARANTINE
            static const uint8_t selected_root[32]=LINNET_N58_QUARANTINE_ROOT_SHA;
            if(!equal(work.region.scan.latest_digest,selected_root,32)||
               work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
               r->native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
               r->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
               !(r->state.flags&LN_N58_JOURNAL_ROOT_OPEN)||r->state.boot.attempt_pending){fail(72);return;}
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            if(os_started&&!os_root_admitted){
                if(!os_root_matches()){fail(60);return;}
                os_root_admitted=true;
            }
#endif
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
            if(work.first.round&&!equal(work.region.scan.latest_digest,work.first.root_sha256,32)){write_fail(15);return;}
            if(work.first.verify_close){
                if(!ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)||work.region.prefix_good!=15u||
                   work.region.prefix_bad||work.region.unreadable||
                   !equal(work.region.scan.latest_digest,work.first.closed_sha256,32)){
                    write_fail(31);return;
                }
                for(unsigned ce=0;ce<4;ce++)if(work.region.prefix_corrected[ce]){write_fail(31);return;}
                if(!ln_n58_volume_raw_source_close(&work.source)){unsafe=true;fail(7);return;}
                work.first.close_complete=true;phase=R_CLOSE_DONE;return;
            }
#endif
            if(!(r->state.flags&LN_N58_JOURNAL_ROOT_OPEN)){
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
                if(r->native_ownership==LN_N58_RECOVERY_NATIVE_CLOSED&&closed_gc_region())return;
#endif
                if(r->native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||r->state.phase!=LN_N58_JOURNAL_ROOT_STABLE){fail(22);return;}
                if(!ln_n58_volume_raw_source_close(&work.source)){unsafe=true;fail(7);return;}
                ln_n58_volume_begin();phase=R_LEGACY;return;
            }
            struct ln_n58_context_policy p;
            if(!ln_n58_recovery_root_scan_map(&work.region.scan,source_epoch,&work.policy,&work.reference)||
               !ln_n58_context_policy_from_root(r,&p)||
               !ln_n58_recovery_scan_begin(&work.maps,&work.policy,&work.reference,work.region.scan.capacity,source_epoch,work.map,sizeof(work.map))||
               !ln_n58_context_scan_begin(&work.context,&p,r->state.context_sha256,work.region.scan.capacity,source_epoch,work.init,4096)){fail(8);return;}
            next=0;phase=R_CONTEXT;return;
        }
        unsigned role=next/128u,row=next%128u;next++;
        unsigned ce=role?work.membership.state.anchor_bank[role-1u]:work.membership.state.primary_bank;
        if(!read_page(ce,row))return;
        bool discover=discovery_region_epoch==source_epoch;
        unsigned previous=work.region.corrected[role];
        /* Blank and failed Boot-BCH reads leave logical untouched. An invalid
         * member keeps a previous frame from being offered to discovery. */
        if(discover)ln_write_le32(work.logical+16,UINT32_MAX);
        bool scanned=ln_n58_recovery_region_page(&work.region,source_epoch,role,row,LN_N58_REGION_READ,
                                                 work.raw,work.logical,work.projection);
        if(discover){
            corrected+=work.region.corrected[role]-previous;
            if(!discover_root(ce,row,true)){fail(5);return;}
        }
        if(!scanned)fail(6);
    }else if(phase==R_CONTEXT){
        unsigned cap=work.region.scan.capacity;
        if(next==3u*cap){
            if(!ln_n58_recovery_scan_finish(&work.maps,source_epoch)||!ln_n58_context_scan_finish(&work.context,source_epoch)){fail(8);return;}
            /* Union assembly suffices for recovery-only reads. Both scans
             * must still describe the SAME consumed physical namespace. */
            for(unsigned member=0;member<3;member++)
                if(work.maps.high_water[member]!=work.region.scan.high_water[member]||
                   work.context.high_water[member]!=work.region.scan.high_water[member]){fail(8);return;}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            if(os_started&&!os_recovery_verified){
                if(!os_root_admitted||!ln_n58_recovery_map_validate(&work.policy,work.map,
                    work.reference.bytes,work.reference.sha256)){fail(59);return;}
                os_map_observe_begin();
                os_recovery_slice=os_recovery_bytes=0;phase=R_OS_RECOVERY_IMAGE;return;
            }
#endif
#if defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) && defined(LINNET_IMAGE_BOOT)
            if(work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_DRAIN){
                if(!native_namespace(LN_N58_RECOVERY_NATIVE_DRAIN,true)||
                   ln_read_le32(work.init+20)!=LN_N58_CONTEXT_DRAIN){fail(9);return;}
                drain_controller_scan_begin();return;
            }
#endif
            if(ln_read_le32(work.init+20)!=LN_N58_CONTEXT_INIT){fail(9);return;}
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
            if(work.first.close_round){if(!close_inventory_begin())write_fail(27);return;}
            if(work.first.round){if(!first_inventory_begin())write_fail(15);return;}
#endif
            if(!ln_n58_wal_mount_begin(&work.native,&work.region.scan,work.init,work.map,work.reference.bytes,&work.source,&NATIVE_WORK)){fail(10);return;}
            phase=R_NATIVE;return;
        }
        unsigned member=next/cap,ordinal=next%cap;next++;
        unsigned row=(work.region.scan.latest.state.apple_bytes+1535u)/1536u+ordinal;
        if(!read_page(work.region.scan.latest.state.anchor_bank[member],row))return;
        bool blank=ff(work.raw,work.hardware.physical_bytes);
        int bits=blank?-1:ln_n58_boot_page_decode(work.raw,work.hardware.physical_bytes,true,work.logical);
        enum ln_n58_recovery_page status=blank?LN_N58_RECOVERY_RAW_FF:bits<0?LN_N58_RECOVERY_OTHER:
            bits?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
        if(!ln_n58_recovery_scan_page(&work.maps,source_epoch,member,ordinal,status,work.logical,work.fragment)||
           !ln_n58_context_scan_page(&work.context,source_epoch,member,ordinal,status,work.logical,work.fragment))fail(8);
    }else if(phase==R_NATIVE){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(work.native.active&&refill_metadata_poll())return;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(work.native.active&&refill_data_poll())return;
#endif
        if(work.native.active){if(!ln_n58_wal_mount_poll(&work.native,source_epoch)){unsafe=work.native.unsafe_latched;fail(10);}return;}
        if(work.native.ready){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
            if(work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL){
                if(!pristine_initial()){
                    if(!initial_namespace(true)||!ln_n58_volume_initial_repair_begin(&work.native)){write_fail(21);return;}
                    work.first.initial_repair=work.first.initial_repair_has_lease=work.first.repair_requested=true;
                    phase=R_INITIAL;return;
                }
                if(NATIVE_WORK.data.committed||NATIVE_WORK.heads.selected.generation){write_fail(21);return;}
                work.first.verified=true;phase=R_FIRST_READY;return;
            }
#endif
#ifdef LINNET_N58_RAM_MAINTENANCE
            if(!maintenance_control_begin()){fail(71);return;}
            phase=R_MAINTENANCE_CONTROL;return;
#else
            phase=R_READY;return;
#endif
        }
        if(ln_n58_wal_mount_original_replay(&work.native,source_epoch)&&ln_n58_volume_initial_begin(&work.native)){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
            if(work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u){
                if(!initial_namespace(true)){write_fail(21);return;}
                work.first.initial_repair=work.first.repair_requested=true;
            }
#endif
            phase=R_INITIAL;
        }
        else fail(11);
    }else if(phase==R_INITIAL||phase==R_LEGACY){
        ln_n58_volume_poll();
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return;}
        if(phase==R_INITIAL?ln_n58_volume_initial_epoch():ln_n58_volume_source_epoch()){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
            if(phase==R_INITIAL){
                if(work.first.initial_repair){
                    work.first.repair_epoch=ln_n58_volume_initial_epoch();
                    for(unsigned n=0;n<32;n++)work.first.closed_sha256[n]=work.region.scan.latest_digest[n];
                    ln_n58_filesystem_abort();phase=R_REPAIR_FAT;
                }else{
                    work.first.reference_index=work.first.reference_count=work.first.reference_bytes=0;
                    phase=R_INITIAL_BASE;
                }
                return;
            }
#endif
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
            if(work.first.drain_closing){
                work.first.repair_epoch=ln_n58_volume_source_epoch();
                for(unsigned n=0;n<32;n++)work.first.closed_sha256[n]=work.region.scan.latest_digest[n];
                work.first.repair_requested=true;ln_n58_filesystem_abort();phase=R_REPAIR_FAT;return;
            }
#endif
            if(phase==R_LEGACY&&!ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
                work.first.repair_epoch=ln_n58_volume_source_epoch();
                for(unsigned n=0;n<32;n++)work.first.closed_sha256[n]=work.region.scan.latest_digest[n];
                work.first.repair_requested=true;ln_n58_filesystem_abort();phase=R_REPAIR_FAT;
#else
                phase=R_CLOSED_REPAIR;
#endif
            }else phase=R_READY;
        }
        else{
            extern void ln_n58_volume_status(uint8_t out[64]);uint8_t status[64];ln_n58_volume_status(status);
            if(ln_read_le32(status+8)==6u||ln_read_le32(status+12))fail(12);
        }
    }
}
void ln_n58_recovery_media_failure(uint32_t out[14]){
    uintptr_t address=(uintptr_t)out,owner=(uintptr_t)&work;
    const unsigned bytes=14u*sizeof(*out);
    if(!address||(address&3u)||address>UINTPTR_MAX-bytes||
       !(address+bytes<=owner||owner+sizeof(work)<=address)||!snapshot_separate(out,bytes))return;
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    owner=(uintptr_t)media_failure;
    if(!(address+bytes<=owner||owner+sizeof(media_failure)<=address))return;
#endif
    for(unsigned n=0;n<14u;n++){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
        out[n]=media_failure[n];
#else
        out[n]=0;
#endif
    }
}
void ln_n58_recovery_diagnostics(uint32_t out[14]){
    if(!snapshot_separate(out,14u*sizeof(*out)))return;
    const uint32_t v[]={phase,error,next,reads,found,corrected,unsafe,work.region.prefix_good,work.region.prefix_bad,
        work.region.scan.latest_mask,work.region.scan.latest.native_ownership,work.native.phase,work.native.error,sizeof(work)};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
#ifdef LINNET_N58_RAM_MAINTENANCE
static bool maintenance_control_begin(void){
    const struct ln_n58_wal_baseline *b=&NATIVE_WORK.baseline;
    if(unsafe||error||!work.native.complete||!work.native.ready||
       work.native.epoch!=source_epoch||!b->wire||b->bytes<516u||
       b->size[0]!=4096u||!(b->flags&LN_N58_WAL_BASELINE_REFERENCES))return false;
    uint16_t controls[3];
    for(unsigned n=0;n<3;n++)controls[n]=ln_read_le16(b->wire+72+2*n);
    maintenance_control.epoch=source_epoch;maintenance_control.complete=false;
    ln_n58_ftl_control_begin(&maintenance_control.control,b->usable,512u,controls,maintenance_control.context);
    return maintenance_control.control.phase==1u&&!maintenance_control.control.error;
}
static void maintenance_control_poll(void){
    struct ln_n58_ftl_control *c=&maintenance_control.control;
    const struct ln_n58_wal_baseline *b=&NATIVE_WORK.baseline;
    if(maintenance_control.epoch!=source_epoch||work.native.epoch!=source_epoch||
       !work.native.complete||unsafe||c->phase!=1u){fail(71);return;}
    unsigned at=c->scanned;
    if(at==1536u){
        ln_n58_ftl_control_finish(c);
        uint32_t tail[14];ln_n58_ftl_control_append(c,tail);
        if(!tail[2]||!equal(maintenance_control.context,b->section[0],4096)){
            fail(71);return;
        }
        maintenance_control.complete=true;phase=R_READY;
#ifdef LINNET_N58_RAM_QUARANTINE
        if(!maintenance_retirement_begin())write_fail(72);
#endif
        return;
    }
    unsigned vb=c->controls[at/512u],page=at%512u,ce=page&3u;
    uint16_t pb;
    if(!ln_n58_wal_baseline_physical(b,ce,vb,&pb)){fail(71);return;}
    if(!read_page(ce,(uint32_t)pb*128u+page/4u))return;
    bool erased=ff(work.raw,work.hardware.physical_bytes);
    if(!erased){
        int corrected_bits=ln_n58_media_page_decode(work.raw,work.hardware.physical_bytes,
            work.region.scan.latest.state.parity[ce],true,NATIVE_WORK.decoded);
        if(corrected_bits<0){fail(71);return;}
        corrected+=(unsigned)corrected_bits;
    }
    ln_n58_ftl_control_page(c,vb*512u+page,erased?0:1,
        erased?0:work.raw,erased?0:NATIVE_WORK.decoded);
    if(c->error)fail(71);
}
static bool maintenance_ready(void){
#ifdef LINNET_N58_RAM_QUARANTINE
    if(!maintenance_retirement.complete)return false;
#endif
    return phase==R_READY&&!unsafe&&!error&&ln_n58_nand_dma_idle()&&
       maintenance_control.complete&&maintenance_control.epoch==source_epoch&&
       work.native.ready&&work.native.complete&&!work.native.active&&!work.native.error&&
       !work.native.unsafe_latched&&work.native.epoch==source_epoch&&
       work.region.scan.latest_mask==7u&&work.region.scan.latest_pristine_mask==7u&&
       NATIVE_WORK.pins.complete&&NATIVE_WORK.data.complete;
}
#ifdef LINNET_N58_RAM_QUARANTINE
static bool maintenance_retirement_begin(void){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    struct ln_n58_wal_data *d=&w->data;
    static const uint8_t selected_root[32]=LINNET_N58_QUARANTINE_ROOT_SHA;
    if(!equal(work.region.scan.latest_digest,selected_root,32)||work.region.scan.latest.state.boot.attempt_pending||
       phase!=R_READY||unsafe||error||!maintenance_control.complete||
       maintenance_control.epoch!=source_epoch||!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       !work.native.ready||!work.native.complete||work.native.active||work.native.error||
       work.native.unsafe_latched||work.native.epoch!=source_epoch||!ln_n58_nand_dma_idle()||
       !d->complete||d->active||d->error||d->unsafe_latched||d->epoch!=source_epoch||
       d->entry!=w->index||!d->overlay.units||d->overlay.units>80u||
       d->slots!=d->overlay.units*128u||d->next!=d->slots)return false;
    uint8_t index_sha[32];struct ln_sha256 hash;
    ln_sha256_init(&hash);ln_sha256_update(&hash,(const uint8_t *)d->entry,d->slots*sizeof(*d->entry));
    ln_sha256_finish(&hash,index_sha);
    if(maintenance_retirement.recovering){
        if(!maintenance_retirement.published||maintenance_retirement.complete||
           w->leases.selected.lease.number!=maintenance_retirement.new_lease||
           w->leases.selected.members!=7u||w->leases.selected.pristine!=7u||
           w->snapshot.complete_mask!=7u||w->snapshot.pristine_mask!=7u||
           w->snapshot.damaged_mask||w->snapshot.unreadable_mask||w->heads.selected.generation||
           !equal(w->leases.selected.lease.retired,maintenance_retirement.retired,10)||
           !equal(index_sha,maintenance_retirement.index_sha256,32)||
           !equal(w->baseline.mapping_sha256,maintenance_retirement.mapping_sha256,32)||
           d->committed!=maintenance_retirement.committed)return false;
        maintenance_retirement.complete=true;return true;
    }
    if(maintenance_retirement.started||work.first.media_requested||
       w->leases.result!=LN_N58_WAL_SCAN_SELECTED||w->leases.selected.members!=7u||
       w->leases.selected.pristine!=7u||!w->heads.selected.generation||w->heads.members!=7u||
       (w->heads.pristine!=3u&&w->heads.pristine!=5u&&w->heads.pristine!=6u)||w->heads.damaged_mask||
       !ln_n58_wal_scan_next_lease(&w->leases,source_epoch,&maintenance_retirement.new_lease))return false;
    unsigned member=0;while(w->heads.pristine&(1u<<member))member++;
    unsigned unit=w->leases.selected.lease.members[member];
    if(unit>=w->leases.policy.units)return false;
    maintenance_retirement.weak=unit;
    maintenance_retirement.ce=w->leases.policy.unit[unit].ce;
    maintenance_retirement.block=w->leases.policy.unit[unit].block;
    maintenance_retirement.old_lease=w->leases.selected.lease.number;
    maintenance_retirement.committed=d->committed;
    for(unsigned n=0;n<10;n++)maintenance_retirement.retired[n]=w->leases.selected.lease.retired[n];
    if(maintenance_retirement.retired[unit>>3]&(1u<<(unit&7u)))return false;
    maintenance_retirement.retired[unit>>3]|=1u<<(unit&7u);
    for(unsigned n=0;n<32;n++){
        maintenance_retirement.index_sha256[n]=index_sha[n];
        maintenance_retirement.mapping_sha256[n]=w->baseline.mapping_sha256[n];
    }
    maintenance_retirement.started=true;
    return ln_n58_recovery_media_prepare();
}
static bool maintenance_retirement_recover(void){
    struct ln_n58_wal_publish *p=&work.first.publication;
    if(!maintenance_retirement.started||maintenance_retirement.published||
       p->active||!p->complete||p->error||p->unsafe_latched||p->phase!=LN_N58_WAL_PUBLISH_DONE||
       p->verified_leases!=7u||p->lease.number!=maintenance_retirement.new_lease||
       !equal(p->lease.retired,maintenance_retirement.retired,10)||
       source_epoch>=UINT32_MAX-1u||!ln_n58_nand_dma_idle())return false;
    for(unsigned n=0;n<3;n++)if(p->verified_base[n]!=p->parts)return false;
    if(!ln_n58_volume_raw_writer_unbind(&work.first.io)||
       !ln_n58_volume_raw_source_close(&work.source))return false;
    maintenance_retirement.published=maintenance_retirement.recovering=true;
    source_epoch++;work.first.media_resume=work.first.media_warm=false;
    maintenance_control.complete=false;
    if(!hardware())return false;
    next=found=0;phase=R_DISCOVER;return true;
}
#endif
#endif
bool ln_n58_recovery_maintenance_retirement(uint8_t out[64]){
#ifdef LINNET_N58_RAM_QUARANTINE
    if(!out)return false;
    for(unsigned n=0;n<64;n++)out[n]=0;
    const uint8_t magic[8]={'L','N','N','4','Q','R','T','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    ln_write_le32(out+8,1);
    ln_write_le32(out+12,(maintenance_retirement.started?1u:0u)|
        (maintenance_retirement.published?2u:0u)|(maintenance_retirement.recovering?4u:0u)|
        (maintenance_retirement.complete?8u:0u)|(unsafe?16u:0u));
    ln_write_le64(out+16,maintenance_retirement.old_lease);
    ln_write_le64(out+24,maintenance_retirement.new_lease);
    const uint32_t values[]={maintenance_retirement.weak,maintenance_retirement.ce,
        maintenance_retirement.block,maintenance_retirement.committed,source_epoch,
        maintenance_retirement.published?7u:0u};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+32+4*n,values[n]);
    unsigned retired=0;for(unsigned n=0;n<80;n++)retired+=(maintenance_retirement.retired[n>>3]>>(n&7u))&1u;
    ln_write_le32(out+56,retired);ln_write_le32(out+60,ln_crc32(out,60));return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_maintenance_control(uint8_t out[64]){
#ifdef LINNET_N58_RAM_MAINTENANCE
    if(!out||!maintenance_ready())return false;
    static const uint8_t magic[8]={'L','N','N','4','C','T','A','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    uint32_t values[14];ln_n58_ftl_control_append(&maintenance_control.control,values);
    for(unsigned n=0;n<13;n++)ln_write_le32(out+8+4*n,values[n]);
    ln_write_le32(out+60,ln_crc32(out,60));return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_maintenance_observe(unsigned page,uint8_t out[64]){
#ifdef LINNET_N58_RAM_MAINTENANCE
    if(!out||page>=9u||!maintenance_ready())return false;
    uint8_t wire[576]={0};const uint8_t magic[8]={'L','N','N','4','M','N','T','1'};
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    const uint32_t header[]={1,576,31,phase,error,source_epoch,
        (uint32_t)r->state.generation,(uint32_t)(r->state.generation>>32),
        r->state.boot.generation,r->native_ownership,0x707,
        r->state.boot.confirmed_slot,r->state.boot.candidate_slot,r->state.boot.attempt_pending};
    for(unsigned n=0;n<14;n++)ln_write_le32(wire+8+4*n,header[n]);
    static const uint8_t own_build[32]=LINNET_BUILD_ID_BYTES;
    const uint8_t *digests[]={work.installation.id,work.region.scan.latest_digest,
        work.installation.recovery_build,work.installation.recovery_sha256,
        NATIVE_WORK.pins.map_sha256,NATIVE_WORK.data.base_sha256,
        NATIVE_WORK.heads.head_sha256,own_build,NATIVE_WORK.baseline.mapping_sha256};
    for(unsigned d=0;d<9;d++)for(unsigned n=0;n<32;n++)wire[64+32*d+n]=digests[d][n];
    const struct ln_n58_wal_baseline *b=&NATIVE_WORK.baseline;
    const struct ln_n58_wal_data *data=&NATIVE_WORK.data;
    const uint32_t inventory[]={b->bytes,b->logical,b->logs,b->free_count,b->sequence,
        NATIVE_WORK.pins.protected_blocks,data->merge_pin_groups,data->merge_reserve_groups,
        data->committed,NATIVE_WORK.heads.selected.generation,NATIVE_WORK.snapshot.parts,
        reads,corrected,(uint32_t)NATIVE_WORK.snapshot.lease.number};
    for(unsigned n=0;n<14;n++)ln_write_le32(wire+352+4*n,inventory[n]);
    ln_write_le32(wire+408,(uint32_t)(NATIVE_WORK.snapshot.lease.number>>32));
    for(unsigned n=0;n<12;n++){
        ln_write_le32(wire+416+4*n,b->entries[n]);ln_write_le32(wire+464+4*n,b->size[n]);
    }
    ln_write_le32(wire+512,work.installation.recovery_bytes);
    ln_write_le32(wire+516,work.native.map_bytes);
    for(unsigned n=0;n<32;n++)wire[520+n]=NATIVE_WORK.policy.init_sha256[n];
    ln_write_le32(wire+572,ln_crc32(wire,572));
    for(unsigned n=0;n<64;n++)out[n]=wire[64*page+n];
    return true;
#else
    (void)page;(void)out;return false;
#endif
}
#ifdef LINNET_N58_RAM_MAINTENANCE
static uint8_t maintenance_media_page[4096] __attribute__((aligned(32)));
static uint32_t maintenance_media_number,maintenance_media_epoch;
static bool maintenance_media_valid;
static uint8_t maintenance_root_wire[4096],maintenance_root_projection[4096];
static uint8_t maintenance_root_sha256[32];
static uint32_t maintenance_root_epoch;
static bool maintenance_root_valid;
#endif
bool ln_n58_recovery_maintenance_media(uint32_t selector,uint8_t out[64]){
#ifdef LINNET_N58_RAM_MAINTENANCE
    uint32_t page=selector>>6,chunk=selector&63u;
    if(!out||!maintenance_ready())return false;
    if(!chunk){
        maintenance_media_valid=false;
        if(!ln_n58_wal_data_read4096(&NATIVE_WORK.data,source_epoch,page,maintenance_media_page))return false;
        maintenance_media_number=page;maintenance_media_epoch=source_epoch;maintenance_media_valid=true;
    }
    if(!maintenance_media_valid||page!=maintenance_media_number||source_epoch!=maintenance_media_epoch)return false;
    for(unsigned n=0;n<64;n++)out[n]=maintenance_media_page[chunk*64u+n];
    return true;
#else
    (void)selector;(void)out;return false;
#endif
}
#if defined(LINNET_N58_RAM_MAINTENANCE) && !defined(LINNET_N58_RAM_QUARANTINE)
static _Alignas(32) uint8_t maintenance_physical_page[4352];
static uint32_t maintenance_physical_number,maintenance_physical_epoch;
static bool maintenance_physical_valid;
#endif
/* Read-only physical evidence for the frozen namespace. Transport slices are
 * not ECC admission, an erased-page proof or permission to mutate/reuse NAND.
 * A fresh first slice performs exactly one native read under the same source;
 * later slices can only expose that retained page in this exact epoch. */
bool ln_n58_recovery_maintenance_physical(uint32_t selector,unsigned bytes,uint8_t out[64]){
#if defined(LINNET_N58_RAM_MAINTENANCE) && !defined(LINNET_N58_RAM_QUARANTINE)
    uint32_t number=selector>>7,chunk=selector&127u,ce=number>>20,row=number&0xfffffu;
    unsigned physical=work.hardware.physical_bytes;
    uintptr_t address=(uintptr_t)out,owner=(uintptr_t)&work,cache=(uintptr_t)maintenance_physical_page;
    if(!address||address>UINTPTR_MAX-64u||
       !(address+64u<=owner||owner+sizeof(work)<=address)||!snapshot_separate(out,64)||
       !(address+64u<=cache||cache+sizeof(maintenance_physical_page)<=address)||
       !maintenance_ready()||work.source.active||work.source.unsafe_latched||
       work.source.epoch!=source_epoch||!work.source.read||work.policy.banks!=4u||
       !work.region.scan.latest.state.physical_blocks||work.region.scan.latest.state.physical_blocks>8192u||
       ce>=4u||row>=work.region.scan.latest.state.physical_blocks*128u||
       (physical!=4224u&&physical!=4314u)||chunk*64u>=physical||
       bytes!=(physical-chunk*64u<64u?physical-chunk*64u:64u))return false;
    if(!chunk){
        maintenance_physical_valid=false;work.source.active=true;
        enum ln_n58_recovery_read_result result=work.source.read(work.source.context,ce,row,
            maintenance_physical_page,physical);
        if((result!=LN_N58_RECOVERY_READ_IDLE&&result!=LN_N58_RECOVERY_READ_FAILED)||!ln_n58_nand_dma_idle()){
            unsafe=true;work.source.unsafe_latched=true;work.native.unsafe_latched=true;return false;
        }
        work.source.active=false;
        if(result!=LN_N58_RECOVERY_READ_IDLE)return false;
        maintenance_physical_number=number;maintenance_physical_epoch=source_epoch;
        maintenance_physical_valid=true;
    }
    if(!maintenance_physical_valid||number!=maintenance_physical_number||
       source_epoch!=maintenance_physical_epoch)return false;
    for(unsigned n=0;n<bytes;n++)out[n]=maintenance_physical_page[chunk*64u+n];
    return true;
#else
    (void)selector;(void)bytes;(void)out;return false;
#endif
}

bool ln_n58_recovery_maintenance_read(unsigned artifact,uint32_t offset,unsigned bytes,uint8_t out[64]){
#ifdef LINNET_N58_RAM_MAINTENANCE
    if(!out||!bytes||bytes>64u||!maintenance_ready())return false;
    const uint8_t *source=0;unsigned size=0;
    if(artifact==1u){source=NATIVE_WORK.baseline.wire;size=NATIVE_WORK.baseline.bytes;}
    else if(artifact==2u&&NATIVE_WORK.heads.selected.generation){source=NATIVE_WORK.head;size=4096;}
    else if(artifact==3u){source=work.init;size=4096;}
    else if(artifact==4u){source=work.map;size=work.native.map_bytes;}
    else if(artifact==5u){
        const struct ln_n58_wal_data *data=&NATIVE_WORK.data;
        /* Frozen physical inventory only. No media reads or write authority. */
        if(data->entry!=NATIVE_WORK.index||data->epoch!=source_epoch||
           !data->overlay.units||data->overlay.units>80u||
           data->slots!=data->overlay.units*128u||data->next!=data->slots)return false;
        source=(const uint8_t *)data->entry;size=data->slots*sizeof(*data->entry);
    }
    else if(artifact==6u){source=NATIVE_WORK.heads.lease_wire;size=4096;}
    else if(artifact==7u){
        if(!offset){
            maintenance_root_valid=false;
            if(!ln_n58_recovery_root_encode(&work.region.scan.latest,
                    maintenance_root_wire,maintenance_root_projection))return false;
            struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,maintenance_root_wire,4096);
            ln_sha256_finish(&h,maintenance_root_sha256);
            if(!equal(maintenance_root_sha256,work.region.scan.latest_digest,32))return false;
            maintenance_root_epoch=source_epoch;maintenance_root_valid=true;
        }
        if(!maintenance_root_valid||maintenance_root_epoch!=source_epoch||
           !equal(maintenance_root_sha256,work.region.scan.latest_digest,32))return false;
        source=maintenance_root_wire;size=4096;
    }
    if(!source||offset>size||bytes>size-offset)return false;
    for(unsigned n=0;n<bytes;n++)out[n]=source[offset+n];return true;
#else
    (void)artifact;(void)offset;(void)bytes;(void)out;return false;
#endif
}
bool ln_n58_recovery_link_observe(uint8_t out[256]){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    uintptr_t address=(uintptr_t)out,owner=(uintptr_t)&work;
    if(!address||address>UINTPTR_MAX-256u||
       !(address+256u<=owner||owner+sizeof(work)<=address)||!snapshot_separate(out,256))return false;
    uint8_t wire[256]={0};const uint8_t magic[8]={'L','N','N','4','R','L','S','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    bool selected=observed_root_current();
#ifdef LN_N58_DRAIN_SHUTDOWN
    if(apple_restore_requested)selected=false; /* Boot blocks are now owned by restoration. */
#endif
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    bool mirrors=selected&&work.region.scan.latest_mask==7u&&work.region.scan.latest_pristine_mask==7u;
    bool recovered=selected&&(r->native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL||
        r->native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE)&&work.native.ready&&work.native.complete&&!work.native.error&&
        !work.native.unsafe_latched&&work.native.epoch==source_epoch;
    uint32_t flags=(selected?1u:0u)|(mirrors?2u:0u)|(recovered?4u:0u)|(unsafe?8u:0u)|16u;
    unsigned version=1;
#ifdef LN_N58_DRAIN_SHUTDOWN
    if(recovery_update_running){
        flags|=96u; /* Separate Apple-storage preparation and boot restoration. */
        static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
        version=2;
        for(unsigned n=0;n<32u;n++)wire[216+n]=build[n];
    }
#endif
    const uint32_t fields[]={version,256,phase,error,source_epoch,selected?r->native_ownership:0,flags,0};
    for(unsigned n=0;n<8;n++)ln_write_le32(wire+8+4*n,fields[n]);
    if(selected){
        ln_write_le64(wire+40,r->state.generation);ln_write_le32(wire+48,r->state.boot.generation);
        ln_write_le32(wire+52,r->state.boot.attempts);ln_write_le32(wire+64,r->state.boot.attempt_pending);
        ln_write_le32(wire+68,work.region.scan.latest_mask|(work.region.scan.latest_pristine_mask<<8));
        ln_write_le32(wire+72,r->usb_logical_bytes);
        for(unsigned n=0;n<32;n++)wire[80+n]=work.region.scan.latest_digest[n];
        ln_write_le32(wire+208,r->state.slot_bytes[0]);ln_write_le32(wire+212,r->state.slot_bytes[1]);
    }
    ln_write_le32(wire+56,selected?r->state.boot.confirmed_slot:LINNET_BOOT_NO_SLOT);
    ln_write_le32(wire+60,selected?r->state.boot.candidate_slot:LINNET_BOOT_NO_SLOT);
    for(unsigned n=0;n<32;n++){
        wire[112+n]=work.installation.id[n];wire[144+n]=work.installation.recovery_build[n];
        wire[176+n]=work.installation.recovery_sha256[n];
    }
    ln_write_le32(wire+252,ln_crc32(wire,252));
    for(unsigned n=0;n<256;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_os_begin(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    ln_n58_startup_trace(1000,0,0,0);
    if(os_started||phase!=R_WAIT||unsafe)return false;
    if(!ln_n58_native_boot_snapshot(&os_boot)){fail(60);return false;}
    ln_n58_startup_trace(1001,0,0,0);
    os_started=true;
    uint8_t *p=(uint8_t *)&work;for(unsigned n=0;n<sizeof(work);n++)p[n]=0;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    clear_publication_snapshot();
    p=(uint8_t *)os_files;for(unsigned n=0;n<sizeof(os_files);n++)p[n]=0;
#endif
    ln_n58_startup_trace(1002,sizeof(work),0,0);
    /* The executing image owns this exact pending attempt. Cold R alone uses
     * RESET; the OS cannot discard its own attempt before readiness. */
    work.first.reset_checked=true;
    if(!installation()){fail(1);return false;}
    ln_n58_startup_trace(1003,0,0,0);
    if(!hardware()){unsafe=true;fail(2);return false;}
    ln_n58_startup_trace(1004,0,0,0);
    phase=R_DISCOVER;return true;
#else
    return false;
#endif
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static bool media_group_live_begin(void);
#endif
void ln_n58_recovery_os_poll(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!os_started||os_quiesced||unsafe||phase==R_FAILED)return;
#ifdef LINNET_IMAGE_OS
    /* A previous warm HEAD rotation can leave verified metadata retirement
     * paused. The active group excludes other writers while it finishes. */
    if(os_media_job.active&&!os_media_job.started&&group_write.phase==GROUP_QUEUED&&phase==R_MEDIA_READY&&
       work.first.media_metadata.epoch==source_epoch&&work.first.media_metadata.live==&work.first.publication&&
       work.first.media_metadata.active&&work.first.media_metadata.paused&&!work.first.media_metadata.complete&&
       !work.first.media.busy&&!work.first.media.pending&&!work.first.media.mutating){poll();return;}
#endif
    if(os_media_job.active&&!os_media_job.started){
        os_media_job.started=true;
        const uint8_t *q=os_media_job.request;uint8_t sha[32];
        base_retirement_digest(q,sizeof(os_media_job.request),sha);
        if(!equal(sha,os_media_job.request_sha256,32)||ln_read_le32(q+132)!=os_media_job.goal||
           ln_read_le32(q+128)!=source_epoch||ln_read_le32(q+252)!=ln_crc32(q,252)||
           !equal(q+16,os_boot.image_header+36,32)||!equal(q+48,os_boot.installation_id,32)||
           !equal(q+80,work.region.scan.latest_digest,32)||ln_read_le64(q+112)!=work.region.scan.latest.state.generation||
           ln_read_le32(q+120)!=work.region.scan.latest.state.boot.generation||ln_read_le32(q+124)!=os_boot.boot_generation){
            os_media_job.active=false;os_media_job.result=4u;write_fail(72);return;
        }
        bool adopted=os_media_job.goal&&work.first.media.have_head&&work.first.media_metadata.complete;
        bool head_only=adopted&&ln_n58_wal_io_data_pages(&work.first.media)>=os_media_job.goal;
        bool foreground=false;
#ifdef LINNET_IMAGE_OS
        if(group_write.phase==GROUP_QUEUED){
            work.first.media_cleanup_round=work.first.media_evacuated=work.first.media_fold_recovered=false;
            if(media_group_live_begin())return;
            if(!refill_recover()){os_media_job.active=false;os_media_job.result=4u;write_fail(72);}
            return;
        }
#endif
        if(!head_only){
            work.first.media_cleanup_round=false;work.first.media_evacuated=false;work.first.media_fold_recovered=false;
            if(adopted)foreground=foreground_checkpoint_available();
        }
        if(!((head_only||foreground)?media_warm_renew():media_recover())){
            os_media_job.active=false;os_media_job.result=4u;write_fail(72);
        }else if(foreground){
            work.first.media_warm=false; /* Finish reclamation in this C1. */
            refill_copy(os_media_job.foreground_inventory_sha256,NATIVE_WORK.data.inventory_sha256,32);
            os_media_job.foreground_epoch=source_epoch;
        }
        return;
    }
    poll();
    os_map_observe_poll();
    os_relocation_poll();
    if(phase==R_READY&&!work.first.media_requested&&os_root_admitted&&os_recovery_verified&&!os_update_requested)
        if(!ln_n58_recovery_media_prepare())write_fail(61);
    if(os_media_job.active&&phase==R_MEDIA_READY){
        if(os_media_job.foreground_epoch){write_fail(72);return;}
        /* A warm lease may expose a valid HEAD budget before its old metadata
         * victims have retired. Keep C1 active (and MSC data commands excluded)
         * through every prefix/erase/FF/final-idle step in this same epoch. */
        const struct ln_n58_wal_reclaim *m=&work.first.media_metadata;
        /* media_warm is already cleared by the lease-to-READY transition.
         * Every active C1 must prove the actual reclaim state directly. */
        bool metadata_retired=m->epoch==source_epoch&&m->phase==LN_N58_WAL_RECLAIM_DONE&&m->complete&&
            !m->active&&!m->paused&&!m->error&&!m->unsafe_latched;
        if(metadata_retired&&!work.first.media.busy&&!work.first.media.pending&&!work.first.media.mutating&&
           observed_root_current()&&ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)&&ln_n58_nand_dma_idle()){
            if(!os_media_refresh_adapter()){
                os_media_job.result=4u;os_media_job.active=false;write_fail(72);return;
            }
            bool drained=!NATIVE_WORK.data.committed&&!NATIVE_WORK.data.base->logs&&
                !work.first.publication.head_generation;
            bool enough=os_media_job.goal?
                ln_n58_wal_io_data_pages(&work.first.media)>=os_media_job.goal:drained;
#ifdef LINNET_IMAGE_OS
            if(group_write.phase==GROUP_ADOPT){
                if(!group_mapping_current()){write_fail(72);return;}
                group_write.phase=GROUP_COMPLETE;
                group_write.payload=0;
            }
#endif
            os_media_job.result=enough&&
                ln_n58_wal_io_write_pages(&work.first.media)>=media_head_floor()?2u:3u;
            os_media_job.active=false;
        }
    }
#endif
}
unsigned ln_n58_recovery_os_state(uint64_t *sectors){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(sectors&&!snapshot_separate(sectors,sizeof(*sectors)))return 2;
    if(!os_started&&phase==R_WAIT&&!unsafe)return 0;
    if(!os_started||os_quiesced||unsafe||phase==R_FAILED)return 2;
    if(phase!=R_MEDIA_READY||!os_root_admitted||!os_recovery_verified||os_update_requested||
       (os_health_requested&&!os_health_verified)||
       !work.first.media.opened||work.first.media.fenced||work.first.media.unsafe_latched)return 0;
    if(sectors)*sectors=(uint64_t)work.first.publication.policy.context.media_pages*8u;
    return 1;
#else
    (void)sectors;return 2;
#endif
}
bool ln_n58_recovery_os_quiesce(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(os_quiesced)return true;
    if(os_relocation_owned){
        if(ln_n58_recovery_os_relocation_state()!=4u||work.source.active||!ln_n58_nand_dma_idle())return false;
        if(!ln_n58_volume_raw_source_close(&work.source))return false;
        os_quiesced=true;return true;
    }
    if((ln_n58_recovery_os_state(0)!=1&&ln_n58_recovery_os_update_state()!=2)||
       work.first.media.busy||work.first.media.pending||
       work.first.files.pending||work.first.files.issued||!ln_n58_nand_dma_idle())return false;
    for(unsigned n=0;n<2;n++)if(os_files[n].bound&&!os_files[n].poisoned){
        if(os_files[n].pending||os_files[n].issued||!ln_n58_wal_fat_drain(os_files+n))return false;
    }
    if(work.first.files.bound&&!work.first.files_released){
        if(!ln_n58_recovery_filesystem_drain())return false;
    }
    if((work.first.io.source&&!ln_n58_volume_raw_writer_unbind(&work.first.io))||
       !ln_n58_volume_raw_source_close(&work.source)){unsafe=true;fail(62);return false;}
    os_quiesced=true;return true;
#else
    return false;
#endif
}
void ln_n58_recovery_os_enter_paired(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_n58_native_boot_paired_recovery()||!ln_n58_recovery_os_confirmed()||
       ln_n58_recovery_os_state(0)!=1u||!ln_n58_nand_dma_idle())return;
    const struct ln_n58_journal_root *r=&work.region.scan.latest.state;
    unsigned slot=os_boot.slot,bytes=os_boot.image_bytes;
    if(slot>=2u||r->boot.confirmed_slot!=slot||r->boot.attempt_pending||
       bytes<192u||bytes>LINNET_STAGE_CAPACITY||r->slot_bytes[slot]!=bytes||
       !equal(r->slot_sha256[slot],os_boot.image_sha256,32))return;

    /* The loader's readback remains in the normal staging window after boot.
     * An intervening upload can replace it. Prove the complete slot identity
     * again before sharing any pointer into that window. */
    const uint8_t *image=(const uint8_t *)(uintptr_t)LINNET_STAGE_ADDRESS;
    uint8_t digest[32];struct ln_sha256 hash;
    ln_sha256_init(&hash);ln_sha256_update(&hash,image,bytes);ln_sha256_finish(&hash,digest);
    const uint8_t *recovery;
    struct ln_image_info info;
    if(equal(digest,os_boot.image_sha256,32)&&
       ln_n58_native_recovery_update(image,bytes,work.installation.recovery_sha256,&recovery,&info))
        ln_n58_platform_enter_recovery(recovery,&info,bytes);
#endif
}
unsigned ln_n58_recovery_os_filesystem_generation(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    return os_health_published&&os_health_verified?1u:0u;
#else
    return 0;
#endif
}
unsigned ln_n58_recovery_os_recovery_bytes(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    return os_started&&os_root_admitted&&os_recovery_verified?work.installation.recovery_bytes:0;
#else
    return 0;
#endif
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static unsigned os_backend_state(void *context){(void)context;return ln_n58_recovery_os_state(0);}
static bool os_backend_rotate(void *context){(void)context;return ln_n58_recovery_media_rotate();}
#endif
bool ln_n58_recovery_os_filesystem_config(struct ln_fat32_config *config){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(ln_n58_recovery_os_state(0)!=1)return false;
    const struct ln_n58_wal_fat_backend backend={.state=os_backend_state,.rotate=os_backend_rotate,
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        .rotate_pages=rotate_fat_write,
#endif
    };
    return ln_n58_wal_fat_bind(os_files+ln_n58_recovery_os_filesystem_generation(),&work.first.media,
        &backend,true,192u,30000000u,config);
#else
    (void)config;return false;
#endif
}
bool ln_n58_recovery_os_confirmed(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    return os_health_verified&&!unsafe&&phase!=R_FAILED;
#else
    return false;
#endif
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static uint32_t display_read_stats[6]; /* admitted, polls, physical reads, max us, refused, fenced */
static void display_read_add(unsigned n,uint32_t amount){
    uint32_t old=display_read_stats[n];display_read_stats[n]=amount>UINT32_MAX-old?UINT32_MAX:old+amount;
}
#endif
/* One verified READ slice between bounded PIO LCD chunks. No namespace work,
 * publication, metadata background service, program, erase or rotation runs
 * here. A caller retains the ordinary ATA/FAT buffers until exact retirement. */
bool ln_n58_recovery_os_display_read(uint32_t now){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    struct ln_n58_wal_io *io=&work.first.media;
    if(!os_started||!os_root_admitted||!os_recovery_verified||!os_health_verified||os_quiesced||
       unsafe||error||phase!=R_MEDIA_READY||!ln_display_busy()||os_media_job.active||
       work.first.update||work.first.update_stage.active||work.source.active||work.first.io.active||
       io->mutating||io->fenced||io->unsafe_latched||(io->busy&&(io->pending||io->op!=LN_N58_WAL_IO_READ))||
       !ln_n58_nand_dma_idle()||!ln_n58_wal_io_root_current(io,&work.region.scan,source_epoch)){
        display_read_add(4,1);return false;
    }
    display_read_add(0,1);
    if(io->busy){
        uint32_t began=ln_time_us(),reads=ln_n58_raw_read_time.calls;
        ln_n58_wal_io_poll(io,now);display_read_add(1,1);
        display_read_add(2,ln_n58_raw_read_time.calls-reads);
        uint32_t elapsed=ln_time_us()-began;if(elapsed>display_read_stats[3])display_read_stats[3]=elapsed;
        if(io->fenced||io->unsafe_latched)display_read_add(5,1);
    }
    return true;
#else
    (void)now;return false;
#endif
}
void ln_n58_recovery_os_display_read_observe(uint8_t out[64],uint32_t usb_generation){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!snapshot_separate(out,64))return;
    const uint8_t magic[8]={'L','N','N','4','D','R','A','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    uint64_t root=work.region.scan.latest.state.generation;
    uint32_t flags=(os_started?1u:0u)|(os_health_verified?2u:0u)|(phase==R_MEDIA_READY?4u:0u);
    const uint32_t words[]={1,usb_generation,display_read_stats[0],display_read_stats[1],display_read_stats[2],
        display_read_stats[3],display_read_stats[4],display_read_stats[5],source_epoch,
        (uint32_t)root,(uint32_t)(root>>32),os_boot.boot_generation,flags};
    for(unsigned n=0;n<13;n++)ln_write_le32(out+8+4*n,words[n]);
    ln_write_le32(out+60,ln_crc32(out,60));
#else
    (void)out;(void)usb_generation;
#endif
}
bool ln_n58_recovery_os_disk_identity(char serial[17],uint32_t *sector_bytes){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!snapshot_separate(serial,17)||!snapshot_separate(sector_bytes,sizeof(*sector_bytes))||
       !ln_n58_recovery_os_confirmed()||
       ln_n58_recovery_os_state(0)!=1u||os_update_requested||os_relocation_owned||
       work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
       work.first.media.busy||work.first.media.pending)return false;
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(r->state.boot.attempt_pending||r->state.boot.confirmed_slot>1u||
       (r->usb_logical_bytes!=512u&&r->usb_logical_bytes!=2048u&&
        r->usb_logical_bytes!=4096u))return false;
    static const char hex[]="0123456789ABCDEF";
    for(unsigned n=0;n<8;n++){
        serial[n*2]=hex[r->state.installation_id[n]>>4];
        serial[n*2+1]=hex[r->state.installation_id[n]&15u];
    }
    serial[16]=0;*sector_bytes=r->usb_logical_bytes;return true;
#else
    (void)serial;(void)sector_bytes;return false;
#endif
}
bool ln_n58_recovery_os_update_allowed(const uint8_t *image,unsigned bytes,const uint8_t expected[32]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    uintptr_t address=(uintptr_t)image;
    if(os_update_requested||os_relocation_owned||!os_health_verified||ln_n58_recovery_os_state(0)!=1||
       !handoff_span(expected,32)||!equal(expected,work.region.scan.latest_digest,32)||
       work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
       r->state.boot.attempt_pending||r->state.boot.confirmed_slot!=os_boot.slot||
       r->state.boot.candidate_slot!=LINNET_BOOT_NO_SLOT||r->state.boot.generation>UINT32_MAX-3u||
       r->state.generation>UINT64_MAX-3u||work.first.update||
       work.first.system.started||!ln_arm1176_runtime_ready()||!ln_n58_nand_dma_idle()||
       !ln_platform_audio_idle()||work.first.media.busy||work.first.media.pending||
       address<LINNET_STAGE_ADDRESS||address>=LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY||
       bytes>LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY-address)return false;
    for(unsigned n=0;n<3;n++)if(work.region.scan.free_pages[n]<3u)return false;
    static const uint8_t empty_build[32]={0};
    return bytes>=192u&&!equal(image+36,empty_build,32)&&!ff(image+36,32)&&
        ln_n58_native_boot_image_capable(image,bytes);
#else
    (void)image;(void)bytes;(void)expected;return false;
#endif
}
bool ln_n58_recovery_os_update_begin(const uint8_t *image,unsigned bytes,const uint8_t expected[32]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_storage_native_update_frozen()||!ln_n58_recovery_os_update_allowed(image,bytes,expected))return false;
    struct ln_n58_wal_fat *old=os_files+ln_n58_recovery_os_filesystem_generation();
    if(!old->bound||old->poisoned||old->pending||old->issued||!ln_n58_wal_fat_drain(old)){
        write_fail(66);return false;
    }
    os_update_requested=true;
    if(!ln_n58_recovery_update_install(os_boot.slot^1u,image,bytes,ln_time_us(),900000000u)){
        write_fail(66);return false;
    }
    return true;
#else
    (void)image;(void)bytes;(void)expected;return false;
#endif
}
unsigned ln_n58_recovery_os_update_state(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(unsafe||phase==R_FAILED)return os_update_requested||ln_storage_native_update_frozen()?3u:0u;
    if(!os_update_requested)return 0;
    return ln_n58_recovery_update_published()?2u:1u;
#else
    return 0;
#endif
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
void ln_n58_recovery_os_update_snapshot(uint32_t words[16]){
    const struct ln_n58_journal_root *root=&work.region.scan.latest.state;
    bool selected=os_root_admitted&&observed_root_current();
    unsigned update=ln_n58_recovery_os_update_state();
    const uint32_t fields[16]={0x41545355u,selected,selected,(uint32_t)root->generation,
        root->boot.generation,selected?root->boot.confirmed_slot:LINNET_BOOT_NO_SLOT,
        selected?root->boot.candidate_slot:LINNET_BOOT_NO_SLOT,root->boot.attempt_pending,
        root->boot.attempts,root->slot_bytes[0],root->slot_bytes[1],update==1u,
        update?work.first.install_slot:LINNET_BOOT_NO_SLOT,work.first.update_stage.offset,unsafe,error};
    for(unsigned n=0;n<16;n++)words[n]=fields[n];
}
#endif
bool ln_n58_recovery_os_observe(uint8_t out[416]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!handoff_span(out,416)||!handoff_separate(out,416,&work,sizeof(work))||!snapshot_separate(out,416)||
       !handoff_separate(out,416,&os_boot,sizeof(os_boot))||
       !handoff_separate(out,416,os_files,sizeof(os_files)))return false;
    uint8_t wire[416]={0};static const uint8_t magic[8]={'L','N','N','4','O','S','W','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    uint64_t sectors=0;unsigned state=ln_n58_recovery_os_state(&sectors);
    bool recovered=work.native.ready&&work.native.complete&&!work.native.error&&
        !work.native.unsafe_latched&&work.native.epoch==source_epoch;
    bool selected=os_root_admitted&&observed_root_current();
    bool mirrors=selected&&work.region.scan.latest_mask==7u&&work.region.scan.latest_pristine_mask==7u;
    uint32_t flags=(os_started?1u:0u)|(selected?2u:0u)|(os_recovery_verified?4u:0u)|
        (mirrors?8u:0u)|(recovered?16u:0u)|(os_health_verified?32u:0u)|
        (state==1&&os_health_verified?64u:0u)|(os_health_requested&&!os_health_verified?128u:0u)|
        (os_quiesced?256u:0u)|(unsafe?512u:0u)|
        (state==1u&&os_health_verified&&ln_n58_native_boot_paired_recovery()?1024u:0u);
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    const uint32_t fields[]={1,416,4,state,phase,error,source_epoch,r->native_ownership,flags,0};
    for(unsigned n=0;n<10;n++)ln_write_le32(wire+8+4*n,fields[n]);
    ln_write_le64(wire+48,r->state.generation);ln_write_le32(wire+56,r->state.boot.generation);
    ln_write_le32(wire+60,r->state.boot.attempts);
    ln_write_le32(wire+64,selected?r->state.boot.confirmed_slot:LINNET_BOOT_NO_SLOT);
    ln_write_le32(wire+68,selected?r->state.boot.candidate_slot:LINNET_BOOT_NO_SLOT);
    ln_write_le32(wire+72,r->state.boot.attempt_pending);
    ln_write_le32(wire+76,os_started?os_boot.slot:LINNET_BOOT_NO_SLOT);
    ln_write_le32(wire+80,os_boot.image_bytes);
    ln_write_le32(wire+84,work.region.scan.latest_mask|(work.region.scan.latest_pristine_mask<<8));
    ln_write_le64(wire+88,sectors);
    const uint8_t *ids[]={work.region.scan.latest_digest,work.installation.id,os_boot.image_sha256};
    for(unsigned f=0;f<3;f++)for(unsigned n=0;n<32;n++)wire[96+f*32+n]=ids[f][n];
    for(unsigned slot=0;slot<2;slot++){
        ln_write_le32(wire+192+4*slot,r->state.slot_bytes[slot]);
        for(unsigned n=0;n<32;n++){
            wire[200+32*slot+n]=r->state.slot_build[slot][n];
            wire[264+32*slot+n]=r->state.slot_sha256[slot][n];
        }
    }
    for(unsigned n=0;n<32;n++){wire[328+n]=work.installation.recovery_build[n];wire[360+n]=work.installation.recovery_sha256[n];}
    ln_write_le32(wire+408,os_boot.boot_generation);ln_write_le32(wire+412,ln_crc32(wire,412));
    for(unsigned n=0;n<416;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_os_lease_observe(uint8_t out[640]){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(!handoff_span(out,640)||!snapshot_separate(out,640)||
       !handoff_separate(out,640,&os_boot,sizeof(os_boot))||
       !os_started||!os_health_verified||os_quiesced||unsafe||os_update_requested||os_media_job.active||
       !source_epoch||source_epoch==UINT32_MAX||
       ln_n58_recovery_os_state(0)!=1u||!observed_root_current()||
       work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
       work.region.scan.latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
       work.first.media.busy||work.first.media.pending||work.first.media.mutating||work.first.media.fenced||
       work.first.media.unsafe_latched||work.first.io.active||work.first.io.unsafe_latched||
       work.source.active||work.source.unsafe_latched||!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    if(p->writer!=&work.first.io||p->writer->source!=&work.source||!p->writer->frozen||
       p->writer->consumed_epoch!=source_epoch||work.source.epoch!=source_epoch||p->epoch!=source_epoch||
       p->data!=&NATIVE_WORK.data||p->work!=&work.first.publish_work||p->snapshot!=publication_snapshot||
       p->pending_head||p->head_failed||p->policy.units<7u||p->policy.units>80u||
       !ln_n58_wal_publish_lease_current(p))return false;
    for(unsigned n=0;n<3u;n++)if(p->lease.members[n]>=p->policy.units||
       (p->lease.retired[p->lease.members[n]>>3]&(1u<<(p->lease.members[n]&7u))))return false;
    if(p->lease.members[0]==p->lease.members[1]||p->lease.members[0]==p->lease.members[2]||
       p->lease.members[1]==p->lease.members[2])return false;
    unsigned retired=0;
    for(unsigned n=0;n<80u;n++){
        if(n>=p->policy.units){if(p->lease.retired[n>>3]&(1u<<(n&7u)))return false;continue;}
        const struct ln_n58_wal_unit *u=p->policy.unit+n;
        if(u->ce>=4u||!u->block||u->block>=p->policy.context.recovery.blocks)return false;
        if(p->lease.retired[n>>3]&(1u<<(n&7u)))retired++;
    }
    if(p->policy.units-retired<7u)return false;
    uint8_t wire[640]={0};static const uint8_t magic[8]={'L','N','N','4','L','S','E','1'};
    for(unsigned n=0;n<8u;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,1u);ln_write_le32(wire+12,640u);
    for(unsigned n=0;n<32u;n++){
        wire[16+n]=os_boot.image_header[36+n];wire[48+n]=os_boot.installation_id[n];
        wire[80+n]=work.region.scan.latest_digest[n];wire[128+n]=p->lease_sha256[n];
        wire[160+n]=p->lease.snapshot_sha256[n];wire[192+n]=p->lease.parent_sha256[n];
    }
    ln_write_le64(wire+112,work.region.scan.latest.state.generation);
    ln_write_le32(wire+120,os_boot.boot_generation);ln_write_le32(wire+124,source_epoch);
    ln_write_le64(wire+224,p->lease.number);ln_write_le32(wire+232,p->policy.units);
    ln_write_le32(wire+236,p->verified_leases);
    for(unsigned n=0;n<10u;n++)wire[240+n]=p->lease.retired[n];
    for(unsigned n=0;n<3u;n++)wire[250+n]=(uint8_t)p->lease.members[n];
    for(unsigned n=0;n<p->policy.units;n++){
        const struct ln_n58_wal_unit *u=p->policy.unit+n;unsigned at=256u+4u*n;
        wire[at]=(uint8_t)u->block;wire[at+1]=(uint8_t)(u->block>>8);wire[at+2]=u->ce;
        wire[at+3]=(p->lease.retired[n>>3]>>(n&7u))&1u;
        for(unsigned m=0;m<3u;m++)if(p->lease.members[m]==n)wire[at+3]|=2u;
    }
    ln_write_le32(wire+636,ln_crc32(wire,636));
    for(unsigned n=0;n<640u;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_os_media_observe(uint8_t out[256]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!os_started||!handoff_span(out,256)||!handoff_separate(out,256,&work,sizeof(work))||!snapshot_separate(out,256)||
       !handoff_separate(out,256,&os_boot,sizeof(os_boot))||
       !handoff_separate(out,256,os_files,sizeof(os_files)))return false;
    uint8_t wire[256]={0};static const uint8_t magic[8]={'L','N','N','4','M','C','S','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,1);ln_write_le32(wire+12,256);
    for(unsigned n=0;n<32;n++){
        wire[16+n]=os_boot.image_header[36+n];wire[48+n]=os_boot.installation_id[n];
    }
    bool selected=os_root_admitted&&observed_root_current();
    bool owner=ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch);
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    bool confirmed=selected&&os_health_verified&&os_boot.slot<2u&&
        r->state.boot.confirmed_slot==os_boot.slot&&!r->state.boot.attempt_pending;
    bool bad=unsafe||work.source.unsafe_latched||work.first.media.unsafe_latched;
    bool idle=!work.first.media.busy&&!work.first.media.pending&&!work.first.media.mutating&&
        !work.first.io.active&&!work.source.active&&ln_n58_nand_dma_idle();
    bool ready=ln_n58_recovery_os_state(0)==1u&&selected&&owner&&confirmed&&!bad&&!os_media_job.active;
    bool valid=ready&&idle;
    uint32_t flags=(ready?1u:0u)|(bad?2u:0u)|(selected?4u:0u)|(confirmed?8u:0u)|
        (idle?16u:0u)|(owner?32u:0u)|(os_recovery_verified?64u:0u)|(valid?128u:0u);
    if(selected){
        for(unsigned n=0;n<32;n++)wire[80+n]=work.region.scan.latest_digest[n];
        ln_write_le64(wire+112,r->state.generation);ln_write_le32(wire+120,r->state.boot.generation);
    }
    ln_write_le32(wire+124,os_boot.boot_generation);ln_write_le32(wire+128,source_epoch);
    ln_write_le32(wire+132,phase==R_MEDIA_GROUP_CENSUS?R_NATIVE:phase);ln_write_le32(wire+136,error);ln_write_le32(wire+140,flags);
    if(valid){
        ln_write_le32(wire+144,ln_n58_wal_io_data_pages(&work.first.media));
        const struct ln_n58_wal_publish *p=&work.first.publication;
        if(p->parts<127u&&p->head_generation<=127u-p->parts)
            ln_write_le32(wire+148,127u-p->parts-p->head_generation);
    }
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    if(work.native.ready&&work.native.complete&&work.native.epoch==source_epoch&&d->overlay.units<=80u){
        uint32_t consumed=0,eligible=0;
        for(unsigned n=0;n<d->overlay.units;n++){
            consumed+=d->physical_high_water[n];
            if(d->unit[n].phase!=LN_N58_WAL_DATA_RETIRED&&!(d->unreadable[n>>5]&(1u<<(n&31u))))eligible++;
        }
        ln_write_le32(wire+152,d->committed);ln_write_le32(wire+156,consumed);
        ln_write_le32(wire+160,d->overlay.units);ln_write_le32(wire+204,d->next);
        ln_write_le32(wire+220,d->merge_reserve_groups);ln_write_le32(wire+224,d->merge_pin_groups);
        ln_write_le32(wire+228,eligible);ln_write_le32(wire+232,d->base->bytes);
        ln_write_le32(wire+236,work.first.publication.parts);
        ln_write_le32(wire+240,d->base->free_count);
    }
    flags|=0x3800u; /* Retained PREFIX fault capture and explicit restart. */
    if(os_media_job.accepted){
        bool failed=unsafe||phase==R_FAILED||os_media_job.result>=3u;
        flags|=failed?0x400u:os_media_job.active?0x100u:0x200u;
        for(unsigned n=0;n<32;n++)wire[164+n]=os_media_job.request[136+n];
        ln_write_le32(wire+196,failed?(os_media_job.result>=3u?os_media_job.result:4u):os_media_job.result);
        ln_write_le32(wire+200,os_media_job.goal);
    }
    ln_write_le32(wire+140,flags);
    ln_write_le32(wire+208,reads);ln_write_le32(wire+252,ln_crc32(wire,252));
#ifdef LINNET_IMAGE_OS
    /* Last C0 sample. The caller binds this 32-byte observation with C0 on
     * both sides of its C2 read. SIO ends at BE0 and C1 starts at C00. */
    /* N4T3: cumulative microseconds for raw windows, decode, PROGRAM profile,
     * SHA update+finish, SHA input bytes, and encode. Same bounded32B slot.
     * Values wrap modulo2^32; no per-page host or storage operation. */
    uint8_t sample[32]={'N','4','T','3'};
    const uint32_t values[]={ln_n58_raw_read_time.total_us,ln_n58_page_decode_time.total_us,
        ln_n58_program_profile_time.total_us,ln_n58_sha256_time.total_us,ln_n58_sha256_bytes,
        ln_n58_page_encode_time.total_us};
    for(unsigned n=0;n<6;n++)ln_write_le32(sample+4+4*n,values[n]);
    ln_write_le32(sample+28,ln_crc32(sample,28));
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xbe0u);
    for(unsigned n=0;n<4;n++)saved[n]=0;
    for(unsigned n=4;n<32;n++)saved[n]=sample[n];
    ln_arm1176_barrier();for(unsigned n=0;n<4;n++)saved[n]=sample[n];ln_arm1176_barrier();
#endif
    for(unsigned n=0;n<256;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_os_media_busy(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    return os_media_job.accepted&&(os_media_job.active||unsafe||phase==R_FAILED);
#else
    return false;
#endif
}
bool ln_n58_recovery_os_media_begin(const uint8_t request[256]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    static const uint8_t magic[8]={'L','N','N','4','M','C','B','1'};
    if(!handoff_span(request,256)||!handoff_separate(request,256,&work,sizeof(work))||!snapshot_separate(request,256)||
       !handoff_separate(request,256,&os_boot,sizeof(os_boot))||
       !equal(request,magic,8)||ln_read_le32(request+8)!=1u||ln_read_le32(request+12)!=256u||
       ln_read_le32(request+252)!=ln_crc32(request,252))return false;
    for(unsigned n=168;n<252;n++)if(request[n])return false;
    bool nonce=false;for(unsigned n=136;n<168;n++)nonce|=request[n]!=0;
    unsigned goal=ln_read_le32(request+132);
    if(!nonce||ff(request+136,32)||goal>2048u)return false;
    /* An uncertain ACK can only be observed. An identical explicit request
     * is idempotent within this exact boot; it never starts another cycle. */
    if(os_media_job.accepted&&equal(request,os_media_job.request,256))return true;
    if(os_media_job.active||unsafe||ln_n58_recovery_os_state(0)!=1u||
       !os_root_admitted||!os_recovery_verified||!os_health_verified||
       !observed_root_current()||!ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)||
       work.first.media.busy||work.first.media.pending||work.first.media.mutating||
       work.first.io.active||work.source.active||!ln_n58_nand_dma_idle())return false;
    struct ln_n58_wal_fat *a=os_files+ln_n58_recovery_os_filesystem_generation();
    if(!a->bound||a->poisoned||a->pending||a->issued||a->waiting_rotation||a->buffer||
       a->io!=&work.first.media)return false;
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(os_boot.slot>=2u||r->state.boot.confirmed_slot!=os_boot.slot||r->state.boot.attempt_pending||
       !equal(request+16,os_boot.image_header+36,32)||!equal(request+48,os_boot.installation_id,32)||
       !equal(request+80,work.region.scan.latest_digest,32)||
       ln_read_le64(request+112)!=r->state.generation||ln_read_le32(request+120)!=r->state.boot.generation||
       ln_read_le32(request+124)!=os_boot.boot_generation||ln_read_le32(request+128)!=source_epoch)return false;
    for(unsigned n=0;n<256;n++)os_media_job.request[n]=request[n];
#ifdef LINNET_IMAGE_OS
    for(unsigned i=0;i<2u;i++)for(unsigned j=0;j<6u;j++)refill_observation[i][j]=0;
#endif
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),os_media_job.request_sha256);
    os_media_job.goal=goal;os_media_job.rounds=0;os_media_job.accepted=true;os_media_job.started=false;
    os_media_job.merge_probe_epoch=os_media_job.merge_probe_hits=os_media_job.failed_merge_epoch=0;
    os_media_job.drain_remaining=NATIVE_WORK.data.committed+NATIVE_WORK.data.base->logs;
    os_media_job.drain_merge_pending=os_media_job.merge_recovery_pending=false;
    os_media_job.active=!goal||ln_n58_wal_io_data_pages(&work.first.media)<goal||
        ln_n58_wal_io_write_pages(&work.first.media)<media_head_floor();
    os_media_job.result=os_media_job.active?1u:2u;return true;
#else
    (void)request;return false;
#endif
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static bool group_mapping_current(void){
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    const struct ln_n58_wal_baseline *base=d->base;
    if(!base||group_write.logical>=base->logical||!ln_n58_wal_data_inventory_current(d))return false;
    const uint8_t *mapped=base->section[3]+6u*group_write.logical;
    if(ln_read_le16(mapped)!=group_write.target||ln_read_le32(mapped+2)!=group_write.sequence)return false;
    for(unsigned i=0;i<d->slots;i++)if(d->entry[i].lpn/512u==group_write.logical)return false;
    return true;
}
bool ln_n58_recovery_os_group_geometry(uint32_t *first_page){
    if(!first_page||!work.native.ready||!os_root_admitted||!os_health_verified||!os_recovery_verified||
       os_update_requested||os_quiesced||unsafe||phase==R_FAILED)return false;
    *first_page=NATIVE_WORK.policy.context.media_first_page;
    return true;
}
bool ln_n58_recovery_os_group_begin(uint64_t sector,const uint8_t *payload,const uint8_t sha[32],
                                    const uint8_t context[116],const uint8_t nonce[16]){
    uint32_t first;
    if(!payload||!sha||!context||!nonce||(sector&7u)||os_media_job.active||
       !ln_n58_recovery_os_group_geometry(&first)||ln_n58_recovery_os_state(0)!=1u)return false;
    unsigned pages=NATIVE_WORK.policy.context.media_pages;
    uint64_t page=sector/8u;
    if(pages<512u||page>pages-512u||first>UINT32_MAX-page||((first+page)%512u))return false;
    unsigned logical=(unsigned)(first+page)/512u,target;bool preserve;
    if(!ln_n58_wal_merge_replace_target(&NATIVE_WORK.data,logical,&target,&preserve))return false;
    /* Use the same independently checked owner, fresh Root and re-admission
     * barriers as a positive refill. Bind the destination and content as well. */
    uint8_t q[256]={'L','N','N','4','M','C','B','1'},address[8];
    ln_write_le32(q+8,1u);ln_write_le32(q+12,sizeof(q));
    refill_copy(q+16,context,116u);ln_write_le32(q+132,1u);ln_write_le64(address,sector);
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,nonce,16u);
    ln_sha256_update(&hash,address,sizeof(address));ln_sha256_update(&hash,sha,32u);ln_sha256_finish(&hash,q+136);
    ln_write_le32(q+252,ln_crc32(q,252));
    if((os_media_job.accepted&&equal(q,os_media_job.request,sizeof(q)))||!ln_n58_recovery_os_media_begin(q))return false;
    group_write.logical=logical;group_write.payload=payload;group_write.normalize_epoch=group_write.recheck_epoch=group_write.recheck_slot=0;
    for(unsigned n=0;n<3u;n++)group_write.weak[n]=0;
    refill_copy(group_write.sha,sha,sizeof(group_write.sha));
    group_write.phase=GROUP_QUEUED;
    os_media_job.active=true;os_media_job.result=1u;
    return true;
}
unsigned ln_n58_recovery_os_group_result(void){
    if(group_write.phase==GROUP_IDLE)return 0;
    if(unsafe||phase==R_FAILED)return 3;
    if(group_write.phase==GROUP_COMPLETE)return 2;
    if(os_media_job.active)return 1;
    return group_write.phase==GROUP_DECLINED?4u:3u;
}
#endif
bool ln_n58_recovery_os_read_fault_reset_ready(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!os_started||!os_root_admitted||!os_recovery_verified||os_quiesced||unsafe||
       phase!=R_FAILED||error!=47u||os_update_requested||os_media_job.active||
       !ln_n58_nand_dma_idle()||work.source.active||work.source.unsafe_latched||
       work.first.media_resume||work.first.update_stage.active||work.first.update_stage.pending||
       work.first.system.active||work.first.system.pending)return false;
    struct ln_n58_wal_fat *a=os_files+ln_n58_recovery_os_filesystem_generation();
    if(!a->bound||a->pending||a->issued||a->waiting_rotation||a->buffer||
       a->io!=&work.first.media)return false;
    return ln_n58_wal_io_read_fault_idle(&work.first.media,source_epoch);
#else
    return false;
#endif
}
void ln_n58_recovery_os_io_fault(unsigned status,int callback_status,unsigned op,unsigned sectors){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!os_started||!status)return;
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(update_fault_admitted&&update_fault_captured)return;
#endif
    static const uint8_t magic[8]={'L','N','N','4','S','I','O','1'};
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xa40u);
    uint8_t previous[416];for(unsigned n=0;n<416;n++)previous[n]=saved[n];
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(update_fault_is_metadata(previous,os_boot.boot_generation,work.first.update_stage.root_sha256))return;
#endif
    if(equal(previous,magic,8)&&(ln_read_le32(previous+8)>=1u&&ln_read_le32(previous+8)<=5u)&&ln_read_le32(previous+12)==416u&&
       equal(previous+16,os_boot.image_header+36,32)&&ln_read_le32(previous+128)==os_boot.boot_generation&&
       ln_read_le32(previous+412)==ln_crc32(previous,412))return;
    uint8_t wire[416]={0};for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,2u);ln_write_le32(wire+12,416u);
    for(unsigned n=0;n<32;n++){
        wire[16+n]=os_boot.image_header[36+n];wire[48+n]=os_boot.installation_id[n];
        wire[80+n]=work.region.scan.latest_digest[n];
    }
    ln_write_le64(wire+112,work.region.scan.latest.state.generation);
    struct ln_n58_wal_io *s=&work.first.media;
    struct ln_n58_wal_fat *a=os_files+ln_n58_recovery_os_filesystem_generation();
    if(os_update_requested&&work.first.update_stage.started&&
       work.first.update_stage.adapter==&work.first.files)a=&work.first.files;
    const uint32_t values[]={os_boot.boot_generation,ln_time_us(),status,(uint32_t)callback_status,
        op,sectors,source_epoch,phase,error,unsafe,work.source.active,work.source.unsafe_latched,
        s->opened,s->busy,s->pending,s->mutating,s->fenced,s->unsafe_latched,s->op,s->completed,
        s->result.error,s->result.detail,s->result.sectors_done,s->result.fenced,s->result.unsafe_latched,
        a->bound,a->pending,a->issued,a->poisoned,a->waiting_rotation,a->completed,a->rotation_epoch,
        work.first.publication.phase,work.first.publication.error,work.first.publication.parts,
        work.first.publication.head_generation,work.first.publication.verified_leases,
        work.first.media_metadata.active,work.first.media_metadata.complete,work.first.media_metadata.paused,
        work.first.media_metadata.verified,work.first.media_metadata.erased,work.native.phase,work.native.error};
    for(unsigned n=0;n<sizeof(values)/sizeof(values[0]);n++)ln_write_le32(wire+128+n*4,values[n]);
    /* Detail2 can mean a known callback failure OR failed adoption. Preserve
     * the transaction before reset discards the distinction. Observation only:
     * no callback, source retirement, ownership change or new NAND operation. */
    const struct ln_n58_wal_mutate *t=&s->transaction[s->slot<2u?s->slot:0u];
    uint32_t target_ce=UINT32_MAX,target_row=UINT32_MAX;
    if(!t->head_phase&&s->slot<2u&&t->work==&work.first.media_work.transaction[s->slot]&&
       t->unit<80u&&t->page<128u){
        target_ce=t->work->units[t->unit].ce;
        target_row=(uint32_t)t->work->units[t->unit].block*128u+t->page;
    }
    if(t->head_phase&&t->member<3u){
        unsigned unit=work.first.publication.lease.members[t->member];
        if(unit<work.first.publication.policy.units){
            target_ce=work.first.publication.policy.unit[unit].ce;
            target_row=(uint32_t)work.first.publication.policy.unit[unit].block*128u+
                work.first.publication.parts+t->generation;
        }
    }
    uint32_t backend[4];ln_n58_volume_raw_write_diagnostics(backend);
    const uint32_t transaction[]={t->phase,t->error,t->active,t->complete,t->unsafe_latched,
        t->adopted,t->verified,t->generation,t->member,t->head_phase,t->epoch,t->lpn,
        t->sequence,t->unit,t->page,s->slot,s->slice,s->stop,backend[0],backend[1],backend[2],
        work.first.publication.pending_head==t,work.first.publication.head_owner==t->previous,
        work.first.publication.head_failed,backend[3],target_ce,target_row};
    for(unsigned n=0;n<sizeof(transaction)/sizeof(transaction[0]);n++)ln_write_le32(wire+304+n*4,transaction[n]);
#if defined(LINNET_IMAGE_OS)
    /* Snapshot the failed callback's existing samples before reset. */
    struct ln_n58_nand_write_fault fault;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    bool head=op==2u&&phase==R_FAILED&&error==47u&&!unsafe&&s->slot<2u&&
        t->work==&work.first.media_work.transaction[s->slot]&&t->live==p&&
        t->phase==LN_N58_WAL_PUBLISH_FAILED&&t->error==2u&&t->head_phase&&t->member<3u&&
        t->epoch==source_epoch&&p->pending_head==t&&p->head_failed;
    bool base=op==4u&&phase==R_FAILED&&(error==46u||error==64u)&&!unsafe&&
        os_media_job.accepted&&os_media_job.active&&os_media_job.started&&p->baseline_merged==(error==64u)&&
        p->phase==LN_N58_WAL_PUBLISH_FAILED&&p->error==2u&&p->failed_phase==LN_N58_WAL_PUBLISH_PROGRAM&&
        !p->active&&!p->complete&&!p->unsafe_latched&&!p->lease_phase&&!p->verified_leases&&
        p->epoch==source_epoch&&p->work==&work.first.publish_work&&
        p->data==&NATIVE_WORK.data&&p->writer==&work.first.io&&p->member<3u&&p->index<p->parts&&
        p->parts<=LN_N58_WAL_SNAPSHOT_PARTS&&p->policy.units<=LN_N58_WAL_UNITS&&p->lease.members[p->member]<p->policy.units;
    if(base){
        const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[p->member];
        target_ce=u->ce;target_row=(uint32_t)u->block*128u+p->index;
    }
    if((head||base)&&backend[0]==1u&&backend[1]==target_ce&&backend[2]==target_row&&backend[3]==85u&&
       ln_n58_nand_write_fault_snapshot(target_ce,target_row,base?p->work->encoded:t->work->encoded,p->physical_bytes,&fault)&&
       equal(fault.expected_sha256,base?p->encoded_sha256:t->encoded_sha256,32u)&&
       (fault.stage==1u||fault.stage==2u||fault.stage==5u||fault.stage==6u)){
        ln_write_le32(wire+8,base?5u:4u);
        for(unsigned n=168u;n<412u;n++)wire[n]=0;
        if(base){
            for(unsigned n=0;n<32u;n++)wire[168u+n]=os_media_job.request[136u+n];
            const uint32_t cursor[]={p->member,p->index,p->parts,p->failed_phase,p->baseline_merged};
            for(unsigned n=0;n<5u;n++)ln_write_le32(wire+200u+4u*n,cursor[n]);
        }else{
            const uint32_t cursor[]={t->phase,t->error,
                (t->active?1u:0u)|(t->complete?2u:0u)|(t->unsafe_latched?4u:0u)|(t->adopted?8u:0u),
                t->generation,t->member,t->head_phase,t->epoch,t->lpn,t->sequence,t->unit,t->page,s->slot,s->slice};
            for(unsigned n=0;n<13u;n++)ln_write_le32(wire+168u+4u*n,cursor[n]);
        }
        const uint32_t detail[]={backend[0],backend[1],backend[2],backend[3],p->physical_bytes,
            fault.stage,fault.pass,fault.first_pass,fault.sample_mask,fault.difference,fault.first_difference};
        for(unsigned n=0;n<11u;n++)ln_write_le32(wire+220u+4u*n,detail[n]);
        for(unsigned n=0;n<32u;n++){
            wire[264u+n]=fault.expected_sha256[n];wire[296u+n]=fault.source_sha256[n];
            wire[328u+n]=fault.raw_sha256[n];wire[360u+n]=fault.first_raw_sha256[n];
        }
        for(unsigned n=0;n<10u;n++)wire[392u+n]=fault.metadata[n];
        ln_write_le32(wire+404u,fault.program_completion_status);
    }
#endif
    ln_write_le32(wire+412,ln_crc32(wire,412));
    for(unsigned n=0;n<8;n++)saved[n]=0;
    for(unsigned n=8;n<416;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)saved[n]=wire[n];ln_arm1176_barrier();
#else
    (void)status;(void)callback_status;(void)op;(void)sectors;
#endif
}

#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static bool media_fault_record_current(const uint8_t wire[320]){
    static const uint8_t magic[8]={'L','N','N','4','M','C','F','1'};
    return equal(wire,magic,8)&&ln_read_le32(wire+8)==1u&&ln_read_le32(wire+12)==320u&&
        equal(wire+16,os_boot.image_header+36,32)&&ln_read_le32(wire+120)==os_boot.boot_generation&&
        equal(wire+128,os_media_job.request+136,32)&&ln_read_le32(wire+316)==ln_crc32(wire,316);
}
static void os_media_fault_capture(void){
    /* First terminal C1 failure, independent of a later ATA error. No NAND
     * query or ownership change. Preserve both the existing first IO record
     * and the complete maintenance state before any optional software reset. */
    ln_n58_recovery_os_io_fault(2,-(int)error,4,0);
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xc00u);
    uint8_t previous[320];for(unsigned n=0;n<320;n++)previous[n]=saved[n];
    if(media_fault_record_current(previous))return;
    uint8_t wire[320]={0};static const uint8_t magic[8]={'L','N','N','4','M','C','F','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];ln_write_le32(wire+8,1);ln_write_le32(wire+12,320);
    for(unsigned n=0;n<32;n++){
        wire[16+n]=os_boot.image_header[36+n];wire[48+n]=os_boot.installation_id[n];
        wire[80+n]=work.region.scan.latest_digest[n];wire[128+n]=os_media_job.request[136+n];
    }
    ln_write_le64(wire+112,work.region.scan.latest.state.generation);
    ln_write_le32(wire+120,os_boot.boot_generation);ln_write_le32(wire+124,source_epoch);
    uint32_t backend[4];ln_n58_volume_raw_write_diagnostics(backend);
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata,*d=&work.first.media_data;
    const struct ln_n58_wal_publish *p=&work.first.publication;const struct ln_n58_wal_io *io=&work.first.media;
    const uint32_t values[]={phase,error,unsafe,os_media_job.goal,4,os_media_job.rounds,
        os_media_job.drain_remaining,os_media_job.drain_merge_pending,work.source.active,work.source.unsafe_latched,
        io->busy,io->pending,io->mutating,io->fenced,io->unsafe_latched,
        m->phase,m->error,m->active,m->complete,m->erased,d->phase,d->error,d->active,d->complete,d->erased,
        work.first.media_cleanup_round,p->phase,p->error,p->active,p->complete,p->verified_leases,
        backend[0],backend[1],backend[2],backend[3],ln_n58_nand_dma_idle(),work.first.media_resume,os_media_job.started};
    for(unsigned n=0;n<38;n++)ln_write_le32(wire+160+4*n,values[n]);
    ln_write_le32(wire+316,ln_crc32(wire,316));
    for(unsigned n=0;n<8;n++)saved[n]=0;for(unsigned n=8;n<320;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)saved[n]=wire[n];ln_arm1176_barrier();
}
#endif
/* Retained failure observation only. The final 320 bytes of the public C2
 * mailbox bind the exact already-frozen C1 record. No successful hot path,
 * physical callback, retry, ownership or error decision depends on it. */
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static void os_merge_fault_capture(uint32_t event_prior){
    if(!os_started||!os_media_job.accepted||phase!=R_FAILED||error!=64u)return;
    uint8_t parent[320],previous[320],wire[320]={0};
    _Static_assert(0xec0u+sizeof(wire)==0x1000u,"C2 merge record bound");
    static const uint8_t parent_magic[8]={'L','N','N','4','M','C','F','1'};
    static const uint8_t magic[8]={'L','N','N','4','M','G','F','1'};
    const volatile uint8_t *p=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xc00u);
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xec0u);
    for(unsigned n=0;n<320u;n++){parent[n]=p[n];previous[n]=saved[n];}
    if(!equal(parent,parent_magic,8)||ln_read_le32(parent+8)!=1u||ln_read_le32(parent+12)!=320u||
       ln_read_le32(parent+316)!=ln_crc32(parent,316)||
       !equal(parent+16,os_boot.image_header+36,32)||!equal(parent+48,os_boot.installation_id,32)||
       !equal(parent+80,work.region.scan.latest_digest,32)||
       ln_read_le64(parent+112)!=work.region.scan.latest.state.generation||
       ln_read_le32(parent+120)!=os_boot.boot_generation||ln_read_le32(parent+124)!=source_epoch||
       !equal(parent+128,os_media_job.request+136,32)||ln_read_le32(parent+160)!=R_FAILED||
       ln_read_le32(parent+164)!=64u||ln_read_le32(parent+176)!=4u)return;
    /* First valid capture wins within this exact C1 attempt. A later boot or
     * nonce cannot adopt it as evidence for a new operation. */
    if(equal(previous,magic,8)&&(ln_read_le32(previous+8)==1u||ln_read_le32(previous+8)==2u)&&ln_read_le32(previous+12)==320u&&
       ln_read_le32(previous+316)==ln_crc32(previous,316)&&
       equal(previous+16,parent+16,32)&&equal(previous+48,parent+80,32)&&
       equal(previous+80,parent+128,32)&&equal(previous+112,parent+112,16)&&
       ln_read_le32(previous+304)==ln_read_le32(parent+316))return;
    const struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
    const struct ln_n58_wal_merge_copy_work *w=&work.first.media_merge_work;
    bool known=m->work==w&&m->data==&NATIVE_WORK.data&&m->writer==&work.first.io&&
        m->proposal==publication_snapshot;
    bool geometry=(m->physical_bytes==4224u||m->physical_bytes==4314u)&&
        m->physical_bytes==work.region.scan.latest.state.physical_bytes;
    unsigned prior=event_prior&0xffffu,event=event_prior>>16;
    uint32_t flags=(m->started?1u:0u)|(m->active?2u:0u)|(m->complete?4u:0u)|
        (m->unsafe_latched?8u:0u)|(m->canceled?16u:0u)|(m->handed_off?32u:0u)|
        (m->preserves_recovery_pins?64u:0u)|(known?128u:0u)|(geometry?256u:0u);
    if(known&&geometry&&event==1u&&prior==LN_N58_MERGE_READ&&
       m->fault_detail>=LN_N58_MERGE_DETAIL_SOURCE_DECODE&&m->fault_detail<=LN_N58_MERGE_DETAIL_DESTINATION_ENCODE)flags|=512u;
    if(known&&geometry&&event==1u&&prior==LN_N58_MERGE_EMPTY&&m->error==7u)flags|=1024u;
    if(known&&geometry&&event==1u&&(prior==LN_N58_MERGE_VERIFY||prior==LN_N58_MERGE_REVERIFY)&&m->error==8u)flags|=2048u;
    if(known&&geometry&&event==1u&&(prior==LN_N58_MERGE_PROGRAM||prior==LN_N58_MERGE_VERIFY||prior==LN_N58_MERGE_REVERIFY))flags|=4096u;
    uint32_t difference=UINT32_MAX,version=1u;
    if(known&&geometry){
        struct ln_sha256 sha;
        ln_sha256_init(&sha);ln_sha256_update(&sha,w->encoded,m->physical_bytes);ln_sha256_finish(&sha,wire+240);
        ln_sha256_init(&sha);ln_sha256_update(&sha,w->raw,m->physical_bytes);ln_sha256_finish(&sha,wire+272);
        for(unsigned n=0;n<10u;n++)wire[196+n]=w->raw[n];
        if(flags&(1024u|2048u))for(unsigned n=0;n<m->physical_bytes;n++){
            unsigned expected=flags&1024u?255u:w->encoded[n];
            if(w->raw[n]!=expected){difference=n|((uint32_t)expected<<16)|((uint32_t)w->raw[n]<<24);break;}
        }
    }
#if defined(LINNET_IMAGE_OS)
    if(known&&geometry&&event==1u&&prior==LN_N58_MERGE_PROGRAM&&m->error==2u&&m->page<512u&&
       m->epoch==source_epoch&&ln_read_le32(parent+284)==1u&&
       ln_read_le32(parent+288)==(m->page&3u)&&
       ln_read_le32(parent+292)==(uint32_t)m->destination[m->page&3u]*128u+m->page/4u&&
       ln_read_le32(parent+296)==85u){
        struct ln_n58_nand_write_fault fault;
        if(ln_n58_nand_write_fault_snapshot(m->page&3u,ln_read_le32(parent+292),w->encoded,m->physical_bytes,&fault)&&
           ((fault.stage==1u&&!fault.pass)||(fault.stage>=2u&&fault.stage<=4u&&fault.pass>=1u&&fault.pass<=2u))){
            version=2u;flags|=8192u;
            if(equal(fault.expected_sha256,m->encoded_sha256,32))flags|=16384u;
            wire[206]=(uint8_t)fault.stage;wire[207]=(uint8_t)fault.pass;
            for(unsigned n=0;n<32u;n++){wire[240+n]=fault.source_sha256[n];wire[272+n]=fault.raw_sha256[n];}
            for(unsigned n=0;n<10u;n++)wire[196+n]=fault.metadata[n];
            difference=fault.difference;
        }
    }
#endif
    for(unsigned n=0;n<8u;n++)wire[n]=magic[n];ln_write_le32(wire+8,version);ln_write_le32(wire+12,320u);
    for(unsigned n=0;n<32u;n++){
        wire[16+n]=parent[16+n];wire[48+n]=parent[80+n];wire[80+n]=parent[128+n];
        wire[208+n]=m->encoded_sha256[n];
    }
    for(unsigned n=0;n<16u;n++)wire[112+n]=parent[112+n];
    const uint32_t fields[]={event_prior,m->phase,m->error,m->fault_detail,m->page,m->logical,m->target,m->epoch,
        flags,m->destination[0],m->destination[1],m->destination[2],m->destination[3],m->physical_bytes,m->deadline,
        ln_time_us(),difference};
    _Static_assert(sizeof(fields)==68u,"C2 merge field count");
    for(unsigned n=0;n<17u;n++)ln_write_le32(wire+128u+4u*n,fields[n]);
    ln_write_le32(wire+304,ln_read_le32(parent+316));ln_write_le32(wire+308,m->sequence);
    ln_write_le32(wire+312,work.first.publication.verified_leases);ln_write_le32(wire+316,ln_crc32(wire,316));
    /* v2 uses error-time independent source and unmodified backend RX hashes.
     * Stage1 has no program/readback and exports no RX evidence. v1 raw is
     * post-check scratch: the bounded BCH checker may have changed it.
     * Meaning flags distinguish a current source, FF or destination read from
     * prior-page scratch. Hashes/first-difference are never retry authority. */
    for(unsigned n=0;n<8u;n++)saved[n]=0;for(unsigned n=8u;n<320u;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8u;n++)saved[n]=wire[n];ln_arm1176_barrier();
}
#endif
bool ln_n58_recovery_os_base_fault_idle(const uint8_t *delivered){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(phase!=R_FAILED||(error!=46u&&error!=64u)||work.native.root_admission_epoch||
       !maintenance_request_at(false,source_epoch)||!observed_root_current()||work.first.update_stage.pending||
       work.first.system.active||work.first.system.pending||ln_n58_volume_boot_unsafe())return false;
    unsigned generation=ln_n58_recovery_os_filesystem_generation();
    if(generation>=sizeof(os_files)/sizeof(os_files[0]))return false;
    const struct ln_n58_wal_fat *a=os_files+generation;
    if(!a->bound||a->poisoned||a->pending||a->issued||a->waiting_rotation||a->buffer||a->io!=&work.first.media)return false;
    uint8_t wire[320];const volatile uint8_t *saved=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xc00u);
    for(unsigned n=0;n<320u;n++)wire[n]=saved[n];
    if((delivered&&!equal(delivered,wire,sizeof(wire)))||!media_fault_record_current(wire)||!equal(wire+48,os_boot.installation_id,32)||
       !equal(wire+80,work.region.scan.latest_digest,32)||ln_read_le64(wire+112)!=work.region.scan.latest.state.generation||
       ln_read_le32(wire+124)!=source_epoch||ln_read_le32(wire+160)!=R_FAILED||ln_read_le32(wire+164)!=error||
       ln_read_le32(wire+168)||ln_read_le32(wire+172)!=os_media_job.goal||ln_read_le32(wire+176)!=4u||
       ln_read_le32(wire+280)||ln_read_le32(wire+300)!=1u)return false;
    uint32_t backend[4];ln_n58_volume_raw_write_diagnostics(backend);
    for(unsigned n=0;n<4u;n++)if(ln_read_le32(wire+284+4u*n)!=backend[n])return false;
    return base_program_fault(error==64u,true);
#else
    (void)delivered;return false;
#endif
}
#include "reclaim_fault_link.h"
bool ln_n58_recovery_os_media_fault_reset_ready(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(reclaim_fault_restart_requested)return reclaim_fault_idle();
    /* Narrow terminal, known-idle cleanup failure. All publication/erase/FF
     * barriers completed; this never resets an active or uncertain mutation,
     * acknowledges a FLUSH, replays C1, or grants another NAND operation. */
    if(!os_started||!os_root_admitted||!os_recovery_verified||!os_health_verified||os_quiesced||unsafe||
       phase!=R_FAILED||error!=49u||!os_media_job.accepted||!os_media_job.started||
       !observed_root_current()||work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
       work.source.active||work.source.unsafe_latched||work.first.io.active||work.first.io.unsafe_latched||
       work.first.media.busy||work.first.media.pending||work.first.media.mutating||work.first.media.unsafe_latched||
       work.first.publication.active||!work.first.publication.complete||work.first.publication.unsafe_latched||
       work.first.publication.error||
       work.first.publication.verified_leases!=7u||work.first.media_metadata.active||
       !work.first.media_metadata.complete||work.first.media_metadata.error||work.first.media_metadata.unsafe_latched||
       work.first.media_data.active||!work.first.media_data.complete||!work.first.media_data.erased||
       work.first.media_data.error||work.first.media_data.unsafe_latched||!work.first.media_cleanup_round||
       NATIVE_WORK.data.unsafe_latched||!ln_n58_nand_dma_idle())return false;
    struct ln_n58_wal_fat *a=os_files+ln_n58_recovery_os_filesystem_generation();
    if(!a->bound||a->pending||a->issued||a->buffer)return false;
    uint8_t wire[320];const volatile uint8_t *saved=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xc00u);
    for(unsigned n=0;n<320;n++)wire[n]=saved[n];
    return media_fault_record_current(wire)&&equal(wire+48,os_boot.installation_id,32)&&
        equal(wire+80,work.region.scan.latest_digest,32)&&
        ln_read_le64(wire+112)==work.region.scan.latest.state.generation&&
        ln_read_le32(wire+124)==source_epoch&&ln_read_le32(wire+164)==49u&&
        ln_read_le32(wire+300)==1u;
#else
    return false;
#endif
}

bool ln_n58_recovery_os_confirm(void){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(os_health_requested||os_health_verified)return !unsafe&&phase!=R_FAILED;
    uint32_t state[32];struct ln_audio_status audio;struct ln_ata_state disk;
    ln_audio_snapshot(&audio);ln_ata_state_snapshot(&disk);
    if(ln_n58_recovery_os_state(0)!=1||!os_root_matches()||
       !ln_arm1176_runtime_ready()||ln_runtime_state(state,32)!=32||!(state[2]&1u)||!state[13]||
       !ln_storage_mounted()||!ln_storage_prepared()||!ln_storage_quiesce_ready()||
       audio.fault||audio.playing||!ln_n58_pcm_idle()||disk.busy||disk.failed||
       work.first.media.busy||work.first.media.pending||!ln_n58_nand_dma_idle())return false;
    if(!work.region.scan.latest.state.boot.attempt_pending){os_health_verified=true;return true;}
    if(!os_files[0].bound||os_files[0].pending||os_files[0].issued||os_files[0].poisoned||
       !ln_n58_wal_fat_drain(os_files)){write_fail(63);return false;}
    os_health_requested=true;
    if(!media_recover()){write_fail(63);return false;}
    work.first.media_resume=false;return true;
#else
    return false;
#endif
}
void ln_n58_recovery_capabilities(uint32_t out[14]){
    if(!snapshot_separate(out,14u*sizeof(*out)))return;
    uint32_t flags=0,state=0,pool_phase=0,pool_error=0,member=0,repair_mask=0,repair_epoch=0;
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    /* Code capabilities only, never physical admission or consumer setup.
     * ABI2 adds the native ACTIVE request owner; no USB mutation command. */
    flags=511u;
    state=(work.first.verified?1u:0u)|(work.first.rollback_requested?2u:0u)|
        (work.first.pool.complete?4u:0u)|(work.first.pool_proved?8u:0u)|
        (work.first.close_complete?16u:0u)|(work.first.repair_requested?32u:0u)|
        (work.first.repair_complete?(work.first.initial_repair?128u:64u):0u)|
        (work.first.capture.complete?256u:0u)|(phase==R_MEDIA_READY&&work.first.media.opened?512u:0u);
    pool_phase=work.first.pool.phase;pool_error=work.first.pool.error;member=work.first.close_member;
    repair_mask=work.first.repair_mask;repair_epoch=work.first.repair_epoch;
#endif
    uint64_t generation=work.region.scan.latest.state.generation;
    const uint32_t v[]={flags?3u:1u,flags,state,source_epoch,pool_phase,pool_error,member,repair_mask,repair_epoch,
        (uint32_t)generation,(uint32_t)(generation>>32),work.region.scan.latest.map.fragments,sizeof(work),0};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
bool ln_n58_recovery_rollback_audit(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_FIRST_READY||unsafe||!work.first.verified||work.first.rollback_requested||
       !ln_n58_nand_dma_idle()||!pristine_initial())return false;
    work.first.rollback_requested=true;return true;
#else
    return false;
#endif
}
bool ln_n58_recovery_capture(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(phase!=R_READY||unsafe||work.first.capture.started||!ln_n58_nand_dma_idle()||
       !ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)||
       r->state.generation>=UINT64_MAX-1u||work.region.prefix_good!=15u||work.region.prefix_bad||
       work.region.primary_tail_bad||work.region.unreadable||
       !ln_n58_recovery_installation_matches(&work.installation,r))return false;
    for(unsigned ce=0;ce<4;ce++)if(work.region.prefix_corrected[ce])return false;
    uint32_t mapping=ln_n58_volume_source_epoch();if(!mapping||mapping==UINT32_MAX)return false;
    /* A mount is identified by its durable CLOSED predecessor, including
     * installation id and semantic generation. An aborted read-only capture
     * may resume that same proposal; an accepted OPEN/close advances Root.
     * No serial, host map, clock guess or compiled per-unit nonce is used. */
    static const uint8_t domain[8]={'L','N','N','4','O','P','N','1'};
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);
    ln_sha256_update(&hash,work.region.scan.latest_digest,32);
    ln_sha256_update(&hash,work.installation.id,32);ln_sha256_finish(&hash,work.first.capture.nonce);
    for(unsigned n=0;n<32;n++)work.first.capture.root_sha256[n]=work.region.scan.latest_digest[n];
    work.first.capture.mapper_epoch=mapping;work.first.capture.started=true;
    ln_n58_filesystem_abort();phase=R_CAPTURE_FAT;return true;
#else
    return false;
#endif
}
bool ln_n58_recovery_return_ready(void){
    if(phase==R_DRAIN_PLAN_SCAN||phase==R_DRAIN_CONTROLLER||phase==R_DRAIN_BUILD||phase==R_DRAIN_SAVE)return false;
#ifdef LINNET_N58_RAM_QUARANTINE
    if(!maintenance_retirement.complete)return false;
#endif
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    if(phase==R_WAIT||phase==R_DISCOVER||phase==R_REGION||
       work.first.closed_gc_requested||work.first.closed_gc_verify||work.first.closed_gc_rebuilt||
       (work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_CLOSED&&
        work.region.scan.latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT))return false;
#endif
    if(work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE&&
       work.region.scan.latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT)return false;
    if(work.first.update&&!work.first.update_verified)return false;
    if(work.first.boot.started&&!work.first.boot_verified&&work.first.boot.phase!=LN_N58_BOOT_FAILED)return false;
    if(work.first.reset_requested&&!work.first.reset_verified)return false;
    if(work.first.update_stage.active||work.first.update_stage.pending)return false;
    if(work.first.system.active||work.first.system.pending||phase==R_SYSTEM_FILES)return false;
    if(work.first.files.bound&&!work.first.files_released)return false;
    if(work.first.media.busy||work.first.media.pending||work.first.media.fenced||
       work.first.media.unsafe_latched||work.first.media_resume||phase==R_MEDIA_LEASE||
       phase==R_MEDIA_RECLAIM||phase==R_MEDIA_DATA_RECLAIM||phase==R_MEDIA_EVACUATE||
       phase==R_MEDIA_MERGE_COPY||phase==R_MEDIA_MERGE_PUBLISH||
       phase==R_ROOT_GC_PUBLISH||phase==R_ROOT_GC_REBUILD||phase==R_CLOSED_GC_PUBLISH||
       phase==R_CLOSED_GC_REBUILD||phase==R_CLOSED_GC_LINEAGE||work.first.root_gc_verify)return false;
    if(work.first.activating&&!work.first.activated)return false;
    if(work.first.capture.opening&&!work.first.capture.opened)return false;
    if(ln_n58_volume_boot_unsafe()||(work.first.repair_requested&&!work.first.repair_complete))return false;
    if(work.first.rollback_requested&&!(phase==R_CLOSE_DONE&&work.first.close_complete))return false;
#endif
    return !unsafe;
}
/* Explicit native integration point, without a USB write command. A completed
 * private physical capture is mandatory; no host Root or map is accepted. */
bool ln_n58_recovery_open(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    if(!work.reference.fragments||work.region.scan.latest.state.generation>UINT64_MAX-8u||
       !ln_n58_context_capacity(work.region.scan.capacity,1u,work.reference.fragments))return false;
#endif
    if(phase!=R_CAPTURED||unsafe||!work.first.capture.complete||work.first.capture.opening||
       !ln_n58_volume_namespace_begin(work.first.capture.mapper_epoch,&work.first.capture))return false;
    work.first.capture.opening=true;phase=R_OPEN_NAMESPACE;return true;
#else
    return false;
#endif
}
bool ln_n58_recovery_activate(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    bool repair=phase==R_READY&&work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE;
#ifdef LINNET_N58_STANDALONE_CANDIDATE
    /* The automatic native installation must preserve enough whole copy
     * groups for every still-owned recovery group and subsequent normal IO.
     * Refuse INITIAL->ACTIVE before any DATA write if that budget is absent. */
    if(!repair&&!NATIVE_WORK.data.merge_full_budget)return false;
#endif
    if(unsafe||work.first.activating||work.first.rollback_requested||
       (repair?!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,true):
            (phase!=R_FIRST_READY||!work.first.verified||!pristine_initial()))||
       !ln_n58_volume_raw_activate_begin(&work.native))return false;
    work.first.activating=true;phase=R_ACTIVATING;return true;
#else
    return false;
#endif
}
/* Native integration entry only. No USB or ordinary installation caller is
 * enabled until cold interrupted-CLOSED repair and hardware qualification. */
bool ln_n58_recovery_initial_close(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(unsafe||work.first.close_requested||!work.first.verified||
       (phase!=R_FIRST_READY&&phase!=R_ROLLBACK_READY)||!pristine_initial()||!ln_n58_nand_dma_idle())return false;
    work.first.rollback_requested=work.first.close_requested=true;return true;
#else
    return false;
#endif
}
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static bool media_merge_metadata_space(const struct ln_n58_wal_mount_work *w){
    const struct ln_n58_wal_scan *s=&w->leases;
    const struct ln_n58_wal_heads *h=&w->heads;
    const struct ln_n58_wal_data *d=&w->data;
    /* Keep enough blank metadata on distinct chips for the closed-copy
     * publication and its following ordinary lease, without erasing first. */
    unsigned blank[4]={0},nonretired=0;
    for(unsigned unit=0;unit<s->policy.units;unit++){
        const struct ln_n58_wal_unit *u=s->policy.unit+unit;
        if(u->ce>=4u)return false;
        bool retired=(s->selected.lease.retired[unit>>3]&(1u<<(unit&7u)))!=0;
        bool unreadable=((s->unreadable[unit>>5]|h->unreadable[unit>>5])&(1u<<(unit&31u)))!=0;
        if(!retired&&!unreadable)nonretired++;
        bool selected=false;for(unsigned n=0;n<3u;n++)selected|=s->selected.lease.members[n]==unit;
        if(!selected&&!retired&&!unreadable&&!s->high_water[unit]&&
           !ln_n58_recovery_pins_protected(d->pins,u->ce,(uint32_t)u->block*128u))blank[u->ce]++;
    }
    unsigned chips=0;for(unsigned ce=0;ce<4u;ce++)chips+=blank[ce]>=2u;
    return nonretired>=7u&&chips>=3u;
}
#ifdef LINNET_IMAGE_OS
static bool media_group_copy_begin(unsigned logical,unsigned target,bool preserve){
    if(!ln_n58_wal_merge_copy_replace_begin(&work.first.media_merge,&NATIVE_WORK.data,logical,target,&work.first.io,
        &work.first.media_merge_work,publication_snapshot,sizeof(publication_snapshot),
        ln_time_us(),120000000u,group_write.payload,512u*4096u,group_write.sha,preserve))return false;
    group_write.target=target;group_write.phase=GROUP_PROGRAM;phase=R_MEDIA_MERGE_COPY;
    return true;
}
static bool media_group_live_begin(void){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;struct ln_n58_wal_data *d=&w->data;
    struct ln_n58_wal_publish *p=&work.first.publication;
    struct ln_n58_wal_io *io=&work.first.media;struct ln_n58_wal_reclaim *meta=&work.first.media_metadata;
    if(phase!=R_MEDIA_READY||group_write.phase!=GROUP_QUEUED||source_epoch>UINT32_MAX-4u||
       !recheck_owner(true)||!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       !ln_n58_recovery_installation_matches(&work.installation,&work.region.scan.latest)||
       !ln_n58_wal_io_root_current(io,&work.region.scan,source_epoch)||!ln_n58_wal_publish_lease_current(p))return group_admission(1);
    if(io->live!=p||io->work!=&work.first.media_work||p->writer!=&work.first.io||p->data!=d||
       p->work!=&work.first.publish_work||p->snapshot!=publication_snapshot||p->lease.number>UINT64_MAX-3u)return group_admission(2);
    if(p->reclaim_corrected_members||!p->parts||p->verified_base[0]!=p->parts||
       p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       w->leases.selected.members!=7u||w->leases.selected.pristine!=7u||w->snapshot.complete_mask!=7u||
       w->snapshot.pristine_mask!=7u||w->heads.damaged_mask||(w->heads.selected.generation&&
       (w->heads.members!=7u||w->heads.pristine!=7u)))return group_admission(3);
    if(d->unreadable[0]||d->unreadable[1]||d->unreadable[2]||meta->active||!meta->complete||meta->paused||
       (!io->have_head&&d->base!=&group_write.baseline))return group_admission(4);
    uint32_t weak[3];
    if(!refill_corrected_units(d,weak))return group_admission(5);
    if(work.first.io.data_readback_corrected||weak[0]||weak[1]||weak[2]){
        if(group_write.recheck_epoch!=source_epoch){
            uint32_t blank[3],changed[3];
            if(group_write.recheck_epoch||!ln_n58_wal_data_inventory_current(d)||
               !ln_n58_volume_raw_recheck_units(&work.native,0,true,blank,changed))return group_admission(6);
            for(unsigned i=0;i<3u;i++){
                if(work.first.io.data_readback_corrected&&
                   (work.first.io.readback_units[i]!=~work.first.io.readback_inverse[i]||
                    (work.first.io.readback_units[i]&~changed[i])))return group_admission(7);
                /* Ordinary B1s already passed full encoded-page readback.
                 * Only corrected reads or writes need a fresh unit census. */
                group_write.weak[i]=weak[i]|(work.first.io.data_readback_corrected?work.first.io.readback_units[i]:0u);
            }
            if(!(group_write.weak[0]|group_write.weak[1]|group_write.weak[2]))return group_admission(7);
            group_write.recheck_slot=0;group_write.recheck_check=group_recheck_check(source_epoch);phase=R_MEDIA_GROUP_CENSUS;return true;
        }
        if(group_write.recheck_slot!=d->slots||group_write.recheck_check!=group_recheck_check(source_epoch)||
           !ln_n58_wal_data_inventory_current(d))return group_admission(8);
        for(unsigned i=0;i<3u;i++)if(weak[i]&~group_write.weak[i])return group_admission(8);
    }
    struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
    *m=(struct ln_n58_wal_merge_copy){0};
    /* Checkpoint the exact previous owner into disjoint mount buffers before
     * recycling its publication snapshot as the replacement proposal. */
    if(!ln_n58_volume_raw_group_renew(io,meta,&work.first.media_data,m,&group_write.baseline,
        group_write.recheck_epoch==source_epoch?group_write.weak:0))return group_admission(io->opened?9u:10u);
    source_epoch=work.source.epoch;
    unsigned target;bool preserve;
    if(!refill_request_at(false,work.native.root_admission_epoch)||!media_merge_metadata_space(w)||
       w->leases.maximum_any!=p->lease.number||!equal(w->leases.selected.sha256,p->lease_sha256,32)||
       w->heads.selected.generation!=p->head_generation||(p->head_generation&&!equal(w->heads.head_sha256,p->head_sha256,32))||
       !ln_n58_wal_merge_replace_target(d,group_write.logical,&target,&preserve))return group_admission(11);
    if(!media_group_copy_begin(group_write.logical,target,preserve))return group_admission(12);
    (void)group_admission(0);return true;
}
static void media_group_recheck_poll(void){
    struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    unsigned slot=group_write.recheck_slot;
    if(!os_media_job.active||!os_media_job.started||group_write.recheck_epoch||d->epoch!=source_epoch||
       work.source.epoch!=source_epoch||ln_read_le32(os_media_job.request+128)!=source_epoch||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||slot>d->slots||
       group_write.recheck_check!=group_recheck_check(source_epoch)){write_fail(72);return;}
    while(slot<d->slots&&!(group_write.weak[slot/4096u]&(1u<<((slot/128u)%32u))))slot=(slot|127u)+1u;
    group_write.recheck_slot=slot;
    if(slot<d->slots){
        if(ln_n58_wal_data_recheck_page(d,source_epoch,slot)){
            group_write.recheck_slot++;group_write.recheck_check=group_recheck_check(source_epoch);return;
        }
        (void)group_admission(13);
        if(d->unsafe_latched||work.source.unsafe_latched||!ln_n58_nand_dma_idle()){write_fail(72);return;}
    }else{
        group_write.recheck_epoch=source_epoch;group_write.recheck_check=group_recheck_check(source_epoch);phase=R_MEDIA_READY;
        if(media_group_live_begin())return;
    }
    /* An uncertain unit cannot supply retained evidence to its fallback. */
    if(!media_recover())write_fail(72);
}
#endif
/* A DATA erase or allocator-fold adoption already requires a full physical
 * recovery. At that one fresh boundary, a provable capacity shortfall can go
 * directly to the existing closed-copy owner. It never opens an ordinary
 * lease merely to rediscover the shortfall and recover the same namespace.
 * This predicate grants no IO; both merge selection and controller binding
 * still validate the freshly recovered state. Any uncertainty uses the normal
 * publication/reclamation path. Post-merge recovery remains mandatory. */
static bool media_fresh_merge_probe(void){
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_writer *io=&work.first.io;
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    const struct ln_n58_wal_data *d=&w->data;
    const struct ln_n58_wal_scan *s=&w->leases;
    const struct ln_n58_wal_heads *h=&w->heads;
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(phase!=R_READY||unsafe||!os_started||!os_root_admitted||!os_recovery_verified||
       !os_health_verified||os_quiesced||os_update_requested||!os_media_job.accepted||
       !os_media_job.active||!os_media_job.started||os_media_job.result!=1u||
       !os_media_job.goal||os_media_job.goal>2048u||source_epoch>UINT32_MAX-3u||
       os_media_job.merge_probe_epoch!=source_epoch||!source_epoch||
       io->source||io->program||io->erase||io->idle||io->active||io->unsafe_latched||
       io->consumed_epoch!=p->epoch||p->epoch>=UINT32_MAX-1u||p->epoch+1u!=source_epoch||
       work.first.media_warm||work.first.media_merge_requested||work.first.media_merge.active||
       base_retirement.pending||work.first.update||work.first.update_stage.active||
       work.first.reset_requested||work.first.activating||work.first.close_requested||
       work.first.media.busy||work.first.media.pending||work.first.media.mutating||
       work.first.media.fenced||work.first.media.unsafe_latched||
       work.native.root!=&work.region.scan||work.native.work!=w||work.native.source!=&work.source||
       work.native.init!=work.init||work.native.map!=work.map||work.native.root_admission_epoch||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!ln_n58_nand_dma_idle()||
       os_boot.slot>=2u||r->state.boot.confirmed_slot!=os_boot.slot||r->state.boot.attempt_pending||
       !equal(os_media_job.request+16,os_boot.image_header+36,32)||
       !equal(os_media_job.request+48,os_boot.installation_id,32)||
       !equal(os_media_job.request+80,work.region.scan.latest_digest,32)||
       ln_read_le64(os_media_job.request+112)!=r->state.generation||
       ln_read_le32(os_media_job.request+120)!=r->state.boot.generation||
       ln_read_le32(os_media_job.request+124)!=os_boot.boot_generation||
       !ln_read_le32(os_media_job.request+128)||ln_read_le32(os_media_job.request+128)>=p->epoch||
       ln_read_le32(os_media_job.request+132)!=os_media_job.goal||
       ln_read_le32(os_media_job.request+252)!=ln_crc32(os_media_job.request,252)||
       !p->complete||p->active||p->phase!=LN_N58_WAL_PUBLISH_DONE||p->error||p->unsafe_latched||
       p->baseline_merged||p->mutation_started||p->head_failed||p->pending_head||p->head_owner||p->head_generation||
       p->data!=d||p->writer!=io||!p->reclamation_started||!p->data_reclamation_started||
       p->verified_leases!=7u||!p->parts||p->verified_base[0]!=p->parts||
       p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       s->selected.lease.number!=s->maximum_any||s->maximum_any!=p->lease.number||s->maximum_any>UINT64_MAX-3u||
       !equal(s->selected.sha256,p->lease_sha256,32)||!equal(p->lease.snapshot_sha256,d->base_sha256,32)||
       h->selected.generation||h->members||h->pristine||h->damaged_mask)return false;
    for(unsigned n=0;n<3u;n++)if(h->high_water[n]!=p->parts+1u)return false;
    const struct ln_n58_wal_reclaim *reclaim[]={&work.first.media_metadata,&work.first.media_data};
    for(unsigned n=0;n<2u;n++){
        const struct ln_n58_wal_reclaim *v=reclaim[n];
        if(v->live!=p||v->epoch!=p->epoch||v->phase!=LN_N58_WAL_RECLAIM_DONE||
           !v->complete||v->active||v->paused||v->error||v->unsafe_latched||v->data_mode!=(n!=0)||
           v->victim!=v->units||v->erased!=v->verified)return false;
    }
    if(work.first.media_data.erased?
        (!work.first.media_cleanup_round||work.first.media_fold_recovered):!work.first.media_fold_recovered)return false;
    if(!ln_n58_wal_mount_active_root_repair(&work.native,source_epoch))return false;
    uint8_t inventory[32];ln_n58_wal_data_inventory_digest(d,inventory);
    if(!equal(inventory,d->inventory_sha256,32)||d->overlay.units<8u||
       ln_n58_wal_data_merge_needs_fold_recovery(d)||
       (!work.first.media_evacuated&&media_fragmented()&&!media_productive_merge()))return false;
    uint32_t merge_reserved[3];unsigned first_reserve;
    if(!ln_n58_wal_data_merge_reserves(d,merge_reserved,&first_reserve))return false;
    unsigned upper=0;
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_data_allocator_unit(d,n,&u)||d->physical_high_water[n]>128u)return false;
        bool live=false;for(unsigned b=0;b<16u;b++)live|=u.committed[b]!=0;
        /* Prefer an additional empty-unit erase over a group copy. Reserved
         * merge groups cannot supply ordinary append capacity. The allocator
         * validates their exact tuples; count other holes and reserves in this
         * upper bound so uncertainty can only miss a scheduling improvement. */
        if(d->physical_high_water[n]&&!live)return false;
        if(!(merge_reserved[n>>5]&(1u<<(n&31u))))upper+=128u-d->physical_high_water[n];
    }
    if(upper>=os_media_job.goal)return false;
    return media_merge_metadata_space(w);
}
#endif
static bool media_begin(void){
    if(phase!=R_READY||unsafe||work.first.rollback_requested||
       work.first.media.busy||work.first.media.pending||work.first.media.fenced||work.first.media.unsafe_latched||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!work.native.ready||!work.native.complete||
       work.native.active||work.native.error||work.native.unsafe_latched||!ln_n58_nand_dma_idle()||
       !ln_n58_recovery_installation_matches(&work.installation,&work.region.scan.latest))return false;
    /* A new lease is derived from the freshly recovered highest namespace;
     * no host page, lease counter or completion receipt supplies it. */
    unsigned logical=0,target=0;bool preserve=false,merge=work.first.media_merge_requested;
    if(work.first.media_merge_before_evacuation){
        /* Re-select after full recovery. Losing either the destination or the
         * capacity advantage returns to ordinary publication and reclamation. */
        work.first.media_merge_before_evacuation=false;
        if(!media_productive_merge()){merge=false;work.first.media_merge_requested=false;}
    }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    bool early=media_fresh_merge_probe();os_media_job.merge_probe_epoch=0;
    if(early&&!media_merge_choose(&logical,&target,&preserve))early=false;
    if(early){
        if(++os_media_job.rounds>80u){write_fail(72);return false;}
        os_media_job.merge_probe_hits++;merge=true;
    }
#endif
    uint32_t consumed=work.first.io.consumed_epoch;
    work.first.io=(struct ln_n58_wal_writer){.source=&work.source,.frozen=true,.consumed_epoch=consumed};
    work.first.media_requested=true;
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(group_write.phase==GROUP_QUEUED&&os_media_job.active&&os_media_job.started){
        logical=group_write.logical;
        if(refill_request_current(false)&&!work.native.root_admission_epoch&&
           source_epoch<=UINT32_MAX-3u&&w->leases.maximum_any<=UINT64_MAX-3u&&
           !w->heads.damaged_mask&&ln_n58_wal_mount_active_root_repair(&work.native,source_epoch)&&
           media_merge_metadata_space(w)&&ln_n58_wal_merge_replace_target(&w->data,logical,&target,&preserve)){
            struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
            *m=(struct ln_n58_wal_merge_copy){0};
            if(!ln_n58_volume_raw_merge_bind(&work.source,&work.first.io,&work.native,m)||
               !media_group_copy_begin(logical,target,preserve)){
                merge_failure(7u,m->phase);return false;
            }
            return true;
        }
        /* No replacement data was programmed. Reopen the ordinary lease. */
        group_write.phase=GROUP_DECLINED;
        group_write.payload=0;
    }
#endif
    if(merge){
        bool chosen=!work.first.media_merge_requested||media_merge_choose(&logical,&target,&preserve);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        struct ln_n58_wal_merge_copy previous;
        if(os_media_job.merge_recovery_pending){
            if(!chosen||!recovered_merge_target(logical,target))return false;
            previous=work.first.media_merge;
        }
#endif
        work.first.media_merge=(struct ln_n58_wal_merge_copy){0};
        if(!chosen||!ln_n58_volume_raw_merge_bind(&work.source,&work.first.io,&work.native,&work.first.media_merge)||
           !(preserve?ln_n58_wal_merge_copy_preserving_pins_begin:ln_n58_wal_merge_copy_begin)(
                &work.first.media_merge,&w->data,logical,target,&work.first.io,&work.first.media_merge_work,
                publication_snapshot,sizeof(publication_snapshot),ln_time_us(),120000000u)){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
            if(os_media_job.merge_recovery_pending){
                /* Bind/begin leave the failed raw and encoded samples intact. */
                work.first.media_merge=previous;return false;
            }
#endif
            merge_failure(7u,work.first.media_merge.phase);return false;
        }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        os_media_job.merge_recovery_pending=false;
#endif
        phase=R_MEDIA_MERGE_COPY;return true;
    }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!base_retirement_apply()){write_fail(46);return false;}
#endif
    if(!ln_n58_volume_raw_writer_bind_mount(&work.source,&work.first.io,&work.native)||
       !ln_n58_wal_publish_begin(&work.first.publication,&w->leases,&w->heads,&w->data,&work.first.io,
            publication_snapshot,sizeof(publication_snapshot),&work.first.publish_work)){
        write_fail(46);return false;
    }
    phase=R_MEDIA_LEASE;return true;
}
#endif
bool ln_n58_recovery_media_prepare(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(!work.first.media_requested&&phase==R_READY&&
       work.region.scan.latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE&&
       (work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u)){
        /* Repair only the selected Root, then independently recover it before
         * media_begin can obtain a new lease. No old-media replay is involved. */
        if(!ln_n58_recovery_activate())return false;
        work.first.media_resume=true;return true;
    }
    return !work.first.media_requested&&media_begin();
#else
    return false;
#endif
}
bool ln_n58_recovery_update_publish(struct ln_n58_wal_update *update){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(!update||phase!=R_MEDIA_READY||unsafe||work.first.update||
       update->adapter!=&work.first.files||!update->retired||!ln_n58_wal_update_prepared(update)||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       work.first.media.busy||work.first.media.pending||work.first.media.fenced||
       work.first.media.unsafe_latched||!ln_n58_nand_dma_idle())return false;
    work.first.update=update;work.first.files_released=true;
    if(!media_recover()){write_fail(51);return false;}
    work.first.media_resume=false;return true;
#else
    (void)update;return false;
#endif
}
bool ln_n58_recovery_boot_reset(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_READY||unsafe||work.first.reset_requested||
       !work.region.scan.latest.state.boot.attempt_pending||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||!work.native.ready||
       !work.native.complete||work.native.error||work.native.unsafe_latched||!ln_n58_nand_dma_idle())return false;
    work.first.reset_requested=true;
    if(!media_begin()){write_fail(55);return false;}
    return true;
#else
    return false;
#endif
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static void update_hash_progress(void *context){
    (void)context;
    /* Called only after bounded real CRC/SHA progress. The update retains
     * STAGE/FAT/Root ownership; only EP0/Link observation runs here. Upload,
     * reset and filesystem mutations remain fenced by the update lock.
     * Do not call runtime/recovery polling recursively from this callback. */
    ln_core_watchdog_feed();(void)ln_n58_os_usb_poll();
}
#endif
bool ln_n58_recovery_update_stage(unsigned slot,const uint8_t *image,unsigned bytes,
    struct ln_fat32 *prepared_files,uint32_t now,uint32_t timeout_us){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_MEDIA_READY||unsafe||work.first.update||work.first.update_stage.started)return false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_n58_wal_update_begin_progress(&work.first.update_stage,&work.first.files,prepared_files,
        slot,image,bytes,now,timeout_us,&work.first.update_work,update_hash_progress,0))return false;
#else
    if(!ln_n58_wal_update_begin(&work.first.update_stage,&work.first.files,prepared_files,
        slot,image,bytes,now,timeout_us,&work.first.update_work))return false;
#endif
    phase=R_UPDATE_FILE;return true;
#else
    (void)slot;(void)image;(void)bytes;(void)prepared_files;(void)now;(void)timeout_us;return false;
#endif
}
bool ln_n58_recovery_system_prepare(bool writable,uint32_t now,uint32_t timeout_us){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_MEDIA_READY||unsafe||!timeout_us||timeout_us>0x7fffffffu||
       work.first.system.started||work.first.update||
       !ln_n58_recovery_filesystem_config(writable,192u,30000000u,&work.first.system.config))return false;
    if(!ln_n58_wal_files_begin(&work.first.system,&work.first.files,&work.first.system.config,now,timeout_us)){
        (void)ln_n58_recovery_filesystem_drain();return false;
    }
    phase=R_SYSTEM_FILES;return true;
#else
    (void)writable;(void)now;(void)timeout_us;return false;
#endif
}
bool ln_n58_recovery_system_ready(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    return phase==R_MEDIA_READY&&!unsafe&&work.first.system.complete&&work.first.system.phase==LN_N58_FILES_READY;
#else
    return false;
#endif
}
bool ln_n58_recovery_update_install(unsigned slot,const uint8_t *image,unsigned bytes,uint32_t now,uint32_t timeout_us){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_MEDIA_READY||unsafe||slot>1u||!image||bytes<132u||bytes>0x00400000u||
       !timeout_us||timeout_us>0x7fffffffu||work.first.install_requested||work.first.update||
       !ln_n58_recovery_system_prepare(true,now,timeout_us))return false;
    work.first.install_requested=true;work.first.install_slot=slot;work.first.install_image=image;
    work.first.install_bytes=bytes;work.first.install_deadline=now+timeout_us;
    update_fault_begin();return true;
#else
    (void)slot;(void)image;(void)bytes;(void)now;(void)timeout_us;return false;
#endif
}
bool ln_n58_recovery_update_published(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    return phase==R_READY&&!unsafe&&work.first.update&&work.first.update_verified;
#else
    return false;
#endif
}
unsigned ln_n58_recovery_link_state(void){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(!repair_hold)return 0;
    if(unsafe||phase==R_FAILED)return 6;
    if(!repair_claimed)return 1;
    if(repair_image_requested){
        if(repair_slot>1u||repair_bytes<192u||repair_bytes>LINNET_STAGE_CAPACITY)return 6;
        if(!ln_n58_recovery_update_published())return 4;
        const struct ln_n58_recovery_root *r=&work.region.scan.latest;
        if(work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
           r->state.boot.attempt_pending||r->state.boot.candidate_slot!=repair_slot||
           r->state.slot_bytes[repair_slot]!=repair_bytes||
           !equal(r->state.slot_build[repair_slot],repair_image_build,32)||
           !equal(r->state.slot_sha256[repair_slot],repair_image_sha256,32))return 6;
        return 5;
    }
    return phase==R_MEDIA_READY?3u:2u;
#else
    return 0;
#endif
}
bool ln_n58_recovery_link_select(void){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(repair_quiesced)return false;
    if(repair_hold)return true;
    if(work.first.boot.started||work.first.boot_verified||work.first.install_requested)return false;
    repair_hold=true;return true;
#else
    return false;
#endif
}
bool ln_n58_recovery_link_claim(const uint8_t expected[32]){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
#ifdef LN_N58_DRAIN_SHUTDOWN
    if(apple_storage_requested)return false;
#endif
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(!expected||!repair_hold||repair_claimed||repair_image_requested||repair_quiesced||
       phase!=R_READY||unsafe||!work.first.root_gc_checked||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       !equal(expected,work.region.scan.latest_digest,32)||
       work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
       r->state.boot.attempt_pending||r->state.boot.generation>UINT32_MAX-3u||
       r->state.generation>UINT64_MAX-3u||!NATIVE_WORK.data.merge_full_budget||
       work.first.boot.started||work.first.system.started||work.first.files.bound||work.first.update||
       work.first.media_requested||work.first.media_resume||!ln_n58_nand_dma_idle())return false;
    for(unsigned n=0;n<3;n++)if(work.region.scan.free_pages[n]<3u)return false;
    repair_claimed=true;
    for(unsigned n=0;n<32;n++)repair_root_sha256[n]=expected[n];
    if(!ln_n58_recovery_media_prepare()){write_fail(69);return false;}
    return true;
#else
    (void)expected;return false;
#endif
}
bool ln_n58_recovery_link_stage_allowed(void){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    return ln_n58_recovery_link_state()==3u&&!repair_quiesced&&
        equal(repair_root_sha256,work.region.scan.latest_digest,32)&&
        work.first.media.opened&&!work.first.media.fenced&&!work.first.media.unsafe_latched&&
        !work.first.media.busy&&!work.first.media.pending&&!work.first.files.bound&&
        !work.first.system.started&&ln_n58_nand_dma_idle();
#else
    return false;
#endif
}
bool ln_n58_recovery_link_install(const uint8_t *image,unsigned bytes,
    const uint8_t expected_root[32],const uint8_t expected_image[32]){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(!image||!expected_root||!expected_image||!ln_n58_recovery_link_stage_allowed()||
       !equal(expected_root,repair_root_sha256,32)||
       (uintptr_t)image!=LINNET_STAGE_ADDRESS||bytes<192u||bytes>LINNET_STAGE_CAPACITY)return false;
    struct ln_image_info info;const struct ln_image_policy policy={.target=1285,.allowed_profiles=LN_N58_NATIVE_OS_PROFILES,
        .ram_start=LINNET_LOAD_ADDRESS,.ram_size=LINNET_OS_CAPACITY-128u};
    if(ln_image_validate(image,bytes,&policy,&info)!=LINNET_IMAGE_OK||
       !ln_n58_native_boot_image_capable(image,bytes))return false;
    struct ln_sha256 hash;uint8_t digest[32];ln_sha256_init(&hash);
    ln_sha256_update(&hash,image,bytes);ln_sha256_finish(&hash,digest);
    if(!equal(digest,expected_image,32))return false;
    unsigned confirmed=work.region.scan.latest.state.boot.confirmed_slot;
    repair_slot=confirmed<2u?(confirmed^1u):0u;repair_bytes=bytes;
    for(unsigned n=0;n<32;n++){repair_image_sha256[n]=digest[n];repair_image_build[n]=info.build_id[n];}
    /* Freeze the staged bytes before the first accepted write job, including
     * failed admission. A connection reset never makes this buffer reusable. */
    repair_image_requested=true;
    if(!ln_n58_recovery_update_install(repair_slot,image,bytes,ln_time_us(),900000000u)){
        write_fail(69);return false;
    }
    return true;
#else
    (void)image;(void)bytes;(void)expected_root;(void)expected_image;return false;
#endif
}
bool ln_n58_recovery_link_job_observe(uint8_t out[512]){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    uintptr_t address=(uintptr_t)out,owner=(uintptr_t)&work;
    if(!address||address>UINTPTR_MAX-512u||
       !(address+512u<=owner||owner+sizeof(work)<=address)||!snapshot_separate(out,512))return false;
    uint8_t wire[512]={0};const uint8_t magic[8]={'L','N','N','4','R','R','P','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,1);ln_write_le32(wire+12,512);ln_write_le32(wire+16,ln_n58_recovery_link_state());
    struct ln_input_state input;ln_input_snapshot(&input);ln_write_le32(wire+20,input.hold?1u:0u);
    if(!ln_n58_recovery_link_observe(wire+32))return false;
    ln_write_le32(wire+288,repair_image_requested?repair_slot:LINNET_BOOT_NO_SLOT);
    ln_write_le32(wire+292,repair_image_requested?repair_bytes:0);
    for(unsigned n=0;n<32;n++){
        wire[296+n]=repair_image_sha256[n];wire[328+n]=repair_image_build[n];
        wire[360+n]=repair_root_sha256[n];
    }
    ln_write_le32(wire+508,ln_crc32(wire,508));
    for(unsigned n=0;n<512;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_link_restart_ready(void){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    struct ln_input_state input;ln_input_snapshot(&input);
    if(input.hold)return false;
    unsigned state=ln_n58_recovery_link_state();
#ifdef LN_N58_DRAIN_SHUTDOWN
    /* An accepted storage handoff remains an exclusive owner, including its
     * CLOSED terminal state. A normal restart could reopen the namespace. */
    if(apple_restore_requested){
        const struct ln_n58_apple_restore *r=apple_restore_controller();
        return apple_restore_admitted&&r->complete&&!r->active&&!r->unsafe_latched&&r->verified==15u&&
            r->phase==LN_N58_APPLE_RESTORE_DONE&&!unsafe&&ln_n58_nand_dma_idle();
    }
    if(apple_storage_requested)return false;
    if(recovery_update_running&&phase==R_FAILED&&error==1u&&!unsafe&&
       !work.source.epoch&&ln_n58_nand_dma_idle())return true;
    /* A paired Recovery can return to normal startup before any repair job
     * claims the frozen volume. Later jobs use the existing OFFER barrier. */
    if(recovery_update_running&&state==1u&&phase==R_READY&&work.first.root_gc_checked&&
       !work.first.media_requested&&!work.region.scan.latest.state.boot.attempt_pending&&
       native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false))return true;
#endif
    return state==5u;
#else
    return false;
#endif
}
bool ln_n58_recovery_link_quiesce(void){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(repair_quiesced)return true;
    if(!ln_n58_recovery_link_restart_ready()||work.first.media.busy||work.first.media.pending||
       work.first.files.pending||work.first.files.issued||!ln_n58_nand_dma_idle())return false;
#ifdef LN_N58_DRAIN_SHUTDOWN
    if(apple_restore_requested){
        ln_n58_filesystem_abort();ln_n58_volume_abort();
        if(!ln_n58_nand_dma_idle()){unsafe=true;fail(7);return false;}
        repair_quiesced=true;return true;
    }
    if(recovery_update_running&&phase==R_FAILED&&!work.source.epoch){
        repair_quiesced=true;return true;
    }
#endif
    if((work.first.io.source&&!ln_n58_volume_raw_writer_unbind(&work.first.io))||
       !ln_n58_volume_raw_source_close(&work.source)){unsafe=true;fail(69);return false;}
    repair_quiesced=true;return true;
#else
    return false;
#endif
}
/* These commands deliberately retain repair_hold. The normal boot-menu
 * controller therefore cannot reopen CLOSED media or enter Apple while a
 * host is observing the accepted handoff. No initial-Root fence is widened. */
bool ln_n58_recovery_apple_storage_begin(const uint8_t request[160]){
#if defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LN_N58_DRAIN_SHUTDOWN)
    static const uint8_t magic[8]={'L','N','N','4','A','P','S','1'};
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(!request||!recovery_update_running||apple_storage_requested||drain_requested||
       !repair_hold||repair_claimed||repair_image_requested||repair_quiesced||
       !equal(request,magic,8)||ln_read_le32(request+8)!=1u||ln_read_le32(request+12)!=160u||
       ln_read_le32(request+156)!=ln_crc32(request,156)||
       !equal(request+48,work.installation.id,32)||
       !equal(request+80,work.region.scan.latest_digest,32)||!equal(request+112,build,32)||
       phase!=R_READY||unsafe||error||!work.first.root_gc_checked||!work.first.reset_checked||
       !observed_root_current()||!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       !work.native.ready||!work.native.complete||work.native.error||work.native.unsafe_latched||
       work.native.epoch!=source_epoch||r->state.boot.attempt_pending||
       r->state.boot.candidate_slot!=LINNET_BOOT_NO_SLOT||r->state.boot.confirmed_slot>1u||
       !r->state.slot_bytes[r->state.boot.confirmed_slot]||
       work.first.boot.started||work.first.system.started||work.first.files.bound||work.first.update||
       work.first.media_requested||work.first.media_resume||!ln_n58_nand_dma_idle())return false;
    unsigned nonzero=0,nonff=0;
    for(unsigned n=16;n<48;n++){nonzero|=request[n];nonff|=request[n]^255u;}
    for(unsigned n=144;n<156;n++)if(request[n])return false;
    if(!nonzero||!nonff)return false;
    for(unsigned n=0;n<160;n++)apple_storage_request[n]=request[n];
    for(unsigned n=0;n<15;n++)apple_storage_fault[n]=0;
    drain_gate=0;
    apple_storage_requested=true;drain_requested=true;
    return true;
#else
    (void)request;return false;
#endif
}
bool ln_n58_recovery_apple_storage_observe(uint8_t out[512]){
#if defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LN_N58_DRAIN_SHUTDOWN)
    uintptr_t address=(uintptr_t)out,owner=(uintptr_t)&work;
    if(!out||address>UINTPTR_MAX-512u||
       !(address+512u<=owner||owner+sizeof(work)<=address)||!snapshot_separate(out,512))return false;
    if(apple_restore_requested){
        /* Historical terminal proof of the preceding job, frozen BEFORE the
         * next owner touched boot blocks. Never a new storage admission. */
        for(unsigned n=0;n<512;n++)out[n]=apple_storage_terminal[n];return true;
    }
    uint8_t wire[512]={0};const uint8_t magic[8]={'L','N','N','4','A','P','O','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    unsigned state=0;
    if(apple_storage_requested){
        state=unsafe||error||phase==R_FAILED?3u:1u;
        if(state==1u&&phase==R_READY&&work.first.repair_complete&&!work.first.drain_closing&&
           observed_root_current()&&ln_n58_recovery_root_scan_closed(&work.region.scan,source_epoch)&&
           work.region.prefix_good==15u&&!work.region.prefix_bad&&!work.region.unreadable&&
           !work.region.primary_tail_bad&&work.region.scan.latest_mask==7u&&
           work.region.scan.latest_pristine_mask==7u&&
           equal(work.first.closed_sha256,work.region.scan.latest_digest,32)&&ln_n58_nand_dma_idle())state=2u;
        for(unsigned n=0;n<160;n++)wire[32+n]=apple_storage_request[n];
    }
    ln_write_le32(wire+8,1);ln_write_le32(wire+12,512);ln_write_le32(wire+16,state);
    if(!ln_n58_recovery_link_observe(wire+192))return false;
    ln_write_le32(wire+508,ln_crc32(wire,508));
    for(unsigned n=0;n<512;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_apple_storage_fault(const uint8_t request[160],uint8_t out[512]){
#if defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LN_N58_DRAIN_SHUTDOWN)
    /* Optional read-only detail for the exact terminal job. The original
     * empty STATE request and its v1 bytes remain unchanged. */
    if(!request||!apple_storage_requested||apple_restore_requested||
       !equal(request,apple_storage_request,160)||
       !ln_n58_recovery_apple_storage_observe(out)||ln_read_le32(out+16)!=3u)return false;
    ln_write_le32(out+8,2);
    for(unsigned n=0;n<15;n++)ln_write_le32(out+448+4*n,apple_storage_fault[n]);
    ln_write_le32(out+508,ln_crc32(out,508));return true;
#else
    (void)request;(void)out;return false;
#endif
}
bool ln_n58_recovery_apple_restore_begin(const uint8_t request[160]){
#if defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LN_N58_DRAIN_SHUTDOWN)
    static const uint8_t magic[8]={'L','N','N','4','A','R','S','1'};
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    if(!request||!recovery_update_running||apple_restore_requested||!apple_storage_requested||
       !repair_hold||repair_claimed||repair_image_requested||repair_quiesced||unsafe||error||
       !equal(request,magic,8)||ln_read_le32(request+8)!=1u||ln_read_le32(request+12)!=160u||
       ln_read_le32(request+156)!=ln_crc32(request,156)||
       !equal(request+48,work.installation.id,32)||!equal(request+80,work.region.scan.latest_digest,32)||
       !equal(request+112,build,32)||!ln_n58_nand_dma_idle()||
       !ln_n58_recovery_apple_storage_observe(apple_storage_terminal)||
       ln_read_le32(apple_storage_terminal+16)!=2u)return false;
    unsigned nonzero=0,nonff=0;
    for(unsigned n=16;n<48;n++){nonzero|=request[n];nonff|=request[n]^255u;}
    for(unsigned n=144;n<156;n++)if(request[n])return false;
    if(!nonzero||!nonff)return false;
    for(unsigned n=0;n<160;n++)apple_restore_request[n]=request[n];
    /* The completed DRAIN controller has released this CPU reservation. The
     * one-shot latch precedes backend admission, including a known refusal. */
    apple_restore_requested=true;
    struct ln_n58_apple_restore *r=apple_restore_controller();
    struct ln_n58_apple_restore_work *w=apple_restore_workspace();
    uint8_t *p=(uint8_t *)r;for(unsigned n=0;n<sizeof(*r);n++)p[n]=0;
    p=(uint8_t *)w;for(unsigned n=0;n<sizeof(*w);n++)p[n]=0;
    apple_restore_admitted=ln_n58_volume_apple_restore_begin(ln_n58_volume_source_epoch(),r,w,&work.region,
        &work.installation,(const uint8_t *)(uintptr_t)0x08800000u,work.installation.recovery_bytes,
        root_gc_prefix,sizeof(root_gc_prefix),ln_time_us(),900000000u);
    return apple_restore_admitted;
#else
    (void)request;return false;
#endif
}
bool ln_n58_recovery_apple_restore_observe(uint8_t out[512]){
#if defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LN_N58_DRAIN_SHUTDOWN)
    uintptr_t address=(uintptr_t)out,owner=(uintptr_t)&work;
    if(!out||address>UINTPTR_MAX-512u||!(address+512u<=owner||owner+sizeof(work)<=address)||
       !snapshot_separate(out,512))return false;
    uint8_t wire[512]={0};const uint8_t magic[8]={'L','N','N','4','A','R','O','1'};
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,1);ln_write_le32(wire+12,512);
    if(apple_restore_requested){
        const struct ln_n58_apple_restore *r=apple_restore_controller();
        unsigned state=!apple_restore_admitted||unsafe||r->error||r->unsafe_latched?3u:r->complete?2u:1u;
        ln_write_le32(wire+16,state);ln_write_le32(wire+20,r->phase);ln_write_le32(wire+24,r->error);
        ln_write_le32(wire+28,r->verified);
        for(unsigned n=0;n<160;n++)wire[32+n]=apple_restore_request[n];
        for(unsigned n=0;n<256;n++)wire[192+n]=apple_storage_terminal[192+n];
        ln_write_le32(wire+448,r->physical_bytes);ln_write_le32(wire+452,r->target);ln_write_le32(wire+456,r->row);
        ln_write_le32(wire+460,ln_n58_recovery_link_restart_ready()?1u:0u);
    }else if(!ln_n58_recovery_link_observe(wire+192))return false;
    ln_write_le32(wire+508,ln_crc32(wire,508));for(unsigned n=0;n<512;n++)out[n]=wire[n];return true;
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_boot_load(uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout_us){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_MEDIA_READY||unsafe||(work.first.update&&!work.first.update_verified)||
       !ln_n58_recovery_system_ready())return false;
#ifdef LINNET_N58_STANDALONE_CANDIDATE
    if(!ln_n58_wal_boot_begin_native(&work.first.boot,&work.first.system,image,capacity,now,timeout_us,&work.first.boot_work))return false;
#else
    if(!ln_n58_wal_boot_begin(&work.first.boot,&work.first.system,image,capacity,now,timeout_us,&work.first.boot_work))return false;
#endif
    /* This fresh system context already proved no pending attempt. A new
     * ATTEMPT in this same runtime must not be treated as a cold-reset event. */
    work.first.reset_checked=true;phase=R_BOOT_IMAGE;return true;
#else
    (void)image;(void)capacity;(void)now;(void)timeout_us;return false;
#endif
}
bool ln_n58_recovery_boot_prepared(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    return phase==R_READY&&!unsafe&&work.first.boot_verified&&work.first.boot_published&&
        equal(work.first.boot_sha256,work.region.scan.latest_digest,32)&&ln_n58_wal_boot_prepared(&work.first.boot);
#else
    return false;
#endif
}
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
static bool handoff_span(const void *p,unsigned bytes){return p&&(uintptr_t)p<=UINTPTR_MAX-bytes;}
static bool handoff_separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return handoff_span(a,an)&&handoff_span(b,bn)&&(x+an<=y||y+bn<=x);
}
#endif
bool ln_n58_recovery_boot_handoff(uint8_t out[512]){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(!ln_n58_recovery_boot_prepared()||!handoff_span(out,512)||
       !handoff_separate(out,512,&work,sizeof(work))||!snapshot_separate(out,512)||
       !handoff_separate(out,512,work.first.boot.image,work.first.boot.bytes))return false;
    const volatile uint32_t *saved=(const volatile uint32_t *)(uintptr_t)0x09fff100u;
    uint32_t source=saved[1],bytes=saved[2],crc=saved[3];
    if(saved[0]!=0x31524e4cu||source!=0x22000050u||bytes<256u||bytes>0xffb0u||
       !handoff_separate(out,512,(const void *)(uintptr_t)source,bytes)||
       ln_crc32((const void *)(uintptr_t)source,bytes)!=crc)return false;
    struct ln_n58_recovery_installation installation;
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    unsigned slot=work.first.boot.slot;
    if(!ln_n58_recovery_installation_find((const void *)(uintptr_t)source,bytes,&installation)||
       !ln_n58_recovery_installation_matches(&installation,r)||slot>1u||
       r->state.slot_bytes[slot]!=work.first.boot.bytes||
       !equal(r->state.slot_sha256[slot],work.first.boot.image_sha256,32)||
       !equal(r->state.slot_build[slot],work.first.boot.image+36,32))return false;
    struct ln_n58_native_boot_handoff h={.root_generation=r->state.generation,.slot=slot,
        .boot_generation=r->state.boot.generation,.image_bytes=work.first.boot.bytes,.source_bytes=bytes,.source_crc=crc};
    for(unsigned n=0;n<32;n++){
        h.installation_id[n]=installation.id[n];h.root_sha256[n]=work.region.scan.latest_digest[n];
        h.image_sha256[n]=work.first.boot.image_sha256[n];
    }
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,(const void *)(uintptr_t)source,bytes);
    ln_sha256_finish(&hash,h.source_sha256);
    for(unsigned n=0;n<128;n++)h.image_header[n]=work.first.boot.image[n];
    return ln_n58_native_boot_handoff_encode(&h,out);
#else
    (void)out;return false;
#endif
}
bool ln_n58_recovery_boot_enter(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    uintptr_t address=(uintptr_t)work.first.boot.image;
    if(address<LINNET_STAGE_ADDRESS||address>=LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY||
       work.first.boot.bytes>LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY-address)return false;
    /* Handoff revalidates the complete prepared ATTEMPT before entry. */
    uint8_t wire[512];
    if(!ln_n58_recovery_boot_handoff(wire)||
       !ln_n58_native_boot_image_capable(work.first.boot.image,work.first.boot.bytes))return false;
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x380u);
    /* Commit the RAM envelope after the complete ATTEMPT barrier. An OS must
     * independently verify executing bytes before admitting its native mapper. */
    for(unsigned n=0;n<8;n++)saved[n]=0;
    for(unsigned n=8;n<512;n++)saved[n]=wire[n];
    volatile uint8_t *receipt=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x580u);
    for(unsigned n=0;n<64;n++)receipt[n]=0;
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)saved[n]=wire[n];ln_arm1176_barrier();
    (void)ln_platform_enter(work.first.boot.image+128,work.first.boot.bytes-128,
        ln_read_le32(work.first.boot.image+24),ln_read_le32(work.first.boot.image+28));
    /* A failed entry can have closed hardware owners. Cold recovery must
     * reject the pending attempt; never resume a partially quiesced runtime. */
    ln_platform_hardware_reset();
#else
    return false;
#endif
}
bool ln_n58_recovery_media_rotate(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if((phase!=R_MEDIA_READY&&!(phase==R_UPDATE_FILE&&work.first.update_stage.active))||unsafe||!work.first.media.opened||
       work.first.media.busy||work.first.media.pending||work.first.media.fenced||work.first.media.unsafe_latched||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false))return false;
    work.first.media_cleanup_round=false;
    work.first.media_evacuated=false;
    work.first.media_fold_recovered=false;
    if(phase==R_MEDIA_READY&&!work.first.update_stage.active&&work.first.media.have_head&&
       work.first.publication.parts+work.first.publication.head_generation>=126u&&
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
       ln_n58_wal_io_data_pages(&work.first.media)>=(fat_rotation_pages?fat_rotation_pages:1u)&&
#else
       ln_n58_wal_io_data_pages(&work.first.media)&&
#endif
       work.first.media_metadata.complete){
        return media_warm_renew();
    }
    if(!media_recover()){write_fail(48);return false;}
    return true;
#else
    return false;
#endif
}
bool ln_n58_recovery_media_start(unsigned op,uint64_t sector,unsigned sectors,uint8_t *buffer,
    uint32_t now,uint32_t timeout_us){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    return phase==R_MEDIA_READY&&!work.first.update_stage.active&&!unsafe&&
        (!work.first.files.bound||work.first.files_released)&&
        ln_n58_wal_io_start(&work.first.media,(enum ln_n58_wal_io_op)op,sector,sectors,buffer,now,timeout_us);
#else
    (void)op;(void)sector;(void)sectors;(void)buffer;(void)now;(void)timeout_us;return false;
#endif
}
unsigned ln_n58_recovery_media_write_pages(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    return phase==R_MEDIA_READY&&!unsafe?ln_n58_wal_io_write_pages(&work.first.media):0;
#else
    return 0;
#endif
}
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
static unsigned filesystem_backend_state(void *context){
    (void)context;
    if(unsafe||phase==R_FAILED)return 2u;
    return phase==R_MEDIA_READY||phase==R_UPDATE_FILE||phase==R_SYSTEM_FILES||phase==R_BOOT_IMAGE?1u:0u;
}
static bool filesystem_backend_rotate(void *context){(void)context;return ln_n58_recovery_media_rotate();}
#endif
bool ln_n58_recovery_filesystem_config(bool writable,unsigned max_read_sectors,uint32_t timeout_us,
    struct ln_fat32_config *config){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase!=R_MEDIA_READY||unsafe||work.first.files_released)return false;
    const struct ln_n58_wal_fat_backend backend={.state=filesystem_backend_state,.rotate=filesystem_backend_rotate,
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        .rotate_pages=rotate_fat_write,
#endif
    };
    return ln_n58_wal_fat_bind(&work.first.files,&work.first.media,&backend,writable,max_read_sectors,timeout_us,config);
#else
    (void)writable;(void)max_read_sectors;(void)timeout_us;(void)config;return false;
#endif
}
bool ln_n58_recovery_filesystem_drain(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(!ln_n58_wal_fat_drain(&work.first.files))return false;
    work.first.files_released=true;return true;
#else
    return false;
#endif
}
void ln_n58_recovery_media_cancel(void){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    if(phase==R_MEDIA_READY)ln_n58_wal_io_cancel(&work.first.media);
#endif
}
bool ln_n58_recovery_media_take(struct ln_n58_wal_io_result *result){
#ifdef LINNET_N58_RECOVERY_WRITE_CANDIDATE
    return work.first.media_requested&&ln_n58_wal_io_take(&work.first.media,result);
#else
    (void)result;return false;
#endif
}
#include "hal/s5l8720/recovery_relocation.inc"
#ifdef LINNET_N58_STANDALONE_CANDIDATE
static void standalone_poll(void){
    if(unsafe||phase==R_FAILED)return;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(repair_hold||repair_quiesced)return;
#endif
    /* RESET owns the intermediate MEDIA_READY lease as well as READY.
     * Starting system/slot loading there would race its independent recovery
     * and leave the pending attempt unrepaired. The normal poll owns RESET. */
    if(work.first.reset_requested&&!work.first.reset_verified)return;
    /* Exact Root/INS2/native-image admission precedes every automatic stage.
     * The diagnostic recovery profile retains its separate explicit flow. */
    const struct ln_n58_recovery_root *r=&work.region.scan.latest;
    if(work.first.boot_verified){
        if(!ln_n58_recovery_boot_enter())write_fail(65);
        return;
    }
    if(phase==R_READY&&r->native_ownership==LN_N58_RECOVERY_NATIVE_CLOSED){
        unsigned confirmed=r->state.boot.confirmed_slot,candidate=r->state.boot.candidate_slot;
        if(r->state.boot.attempt_pending||
           !((confirmed<2u&&r->state.slot_bytes[confirmed])||(candidate<2u&&r->state.slot_bytes[candidate]))){
            write_fail(65);return;
        }
        if(!work.first.capture.started&&!ln_n58_recovery_capture())write_fail(65);
    }else if(phase==R_CAPTURED){
        if(!ln_n58_recovery_open())write_fail(65);
    }else if(phase==R_FIRST_READY){
        if(!ln_n58_recovery_activate())write_fail(65);
    }else if(phase==R_READY&&r->native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE){
        /* Cold pending attempts are repaired/reset by the normal owner first.
         * A fresh attempt prepared in this session reaches the entry above. */
        if(!work.first.root_gc_checked||r->state.boot.attempt_pending||
           (work.first.reset_requested&&!work.first.reset_verified))return;
        if(!NATIVE_WORK.data.merge_full_budget){write_fail(68);return;}
        if(!work.first.media_requested&&!ln_n58_recovery_media_prepare())write_fail(65);
    }else if(phase==R_MEDIA_READY){
        if(!work.first.system.started){
            if(!ln_n58_recovery_system_prepare(false,ln_time_us(),900000000u))write_fail(65);
        }else if(ln_n58_recovery_system_ready()&&!work.first.boot.started){
            if(!ln_n58_recovery_boot_load((uint8_t *)(uintptr_t)LINNET_STAGE_ADDRESS,
                LINNET_STAGE_CAPACITY,ln_time_us(),900000000u))write_fail(65);
        }
    }
}
#endif
_Noreturn void ln_n58_recovery_main(void){
    uint8_t *p=(uint8_t *)&work;for(unsigned n=0;n<sizeof(work);n++)p[n]=0;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    clear_publication_snapshot();
#endif
    if(!ln_core_init()||!ln_input_init())ln_platform_hardware_reset();
#if defined(LN_N58_RECOVERY_STARTUP) && defined(LN_N58_DRAIN_SHUTDOWN)
    recovery_update_running=native_recovery_update_arrived();
    if(recovery_update_running)(void)ln_n58_recovery_link_select();
#endif
    if(!ln_lcd_boot())ln_platform_hardware_reset();
#ifdef LINNET_N58_STANDALONE_CANDIDATE
    /* PMU backlight state may be dark after a button reset. Illuminate the
     * first frame before discovering NAND, even if the OS cannot start. */
    (void)ln_n58_board_light_open();
#endif
    if(!ln_n58_memory_policy_enable()||!ln_n58_os_usb_init())ln_platform_hardware_reset();
    bool probed=false;
    uint32_t shown=UINT32_MAX,startup_step=0;
    for(;;){
        if(!ln_n58_os_usb_poll())ln_platform_hardware_reset();
        struct ln_input_state input;(void)ln_input_poll(&input);
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
        /* On ACTIVE storage, locked Hold selects native recovery rather than
         * entering Apple over the private mapping. Latch before slot loading;
         * later button changes cannot interrupt an admitted NAND operation. */
        if(input.hold)(void)ln_n58_recovery_link_select();
#endif
        if(!probed){
            probed=true;
            if(!installation())fail(1);
            else if(!hardware()){unsafe=true;fail(2);}
            else phase=R_DISCOVER;
        }
        if(!ln_display_busy()){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
            if(!repair_quiesced)
#endif
            poll();
#ifdef LN_N58_DRAIN_SHUTDOWN
            if(drain_requested&&(!repair_hold
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
                ||apple_storage_requested
#endif
                ))drain_shutdown_poll();
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
            if(apple_restore_requested&&apple_restore_admitted&&!repair_quiesced&&apple_restore_controller()->active){
                if(!ln_n58_apple_restore_poll(apple_restore_controller(),ln_time_us())&&
                   apple_restore_controller()->unsafe_latched)unsafe=true;
            }
#endif
#endif
#ifdef LINNET_N58_STANDALONE_CANDIDATE
            standalone_poll();
#endif
        }
        (void)ln_display_service(256);
        bool failed=phase==R_FAILED||phase==R_WAIT;
        unsigned screen=failed?0u:phase==R_READY||phase==R_FIRST_READY||phase==R_MEDIA_READY?2u:1u;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
        bool normal=!failed&&!repair_hold;
#elif defined(LINNET_N58_STANDALONE_CANDIDATE)
        bool normal=!failed;
#else
        bool normal=false;
#endif
        if(normal){
            /* Overall startup advances even while each storage owner repeats
             * its independent Root validation. Avoid redrawing a full frame
             * per NAND page or showing internal recovery terminology. */
            if(phase==R_LEASE_SCAN||phase==R_MEDIA_LEASE||phase==R_MEDIA_RECLAIM||
               phase==R_MEDIA_DATA_RECLAIM||phase==R_MEDIA_READY){if(startup_step<1u)startup_step=1u;}
            if(phase==R_BOOT_IMAGE||phase==R_OS_HEALTHY)startup_step=2u;
            screen=3u+startup_step;
        }
        if(screen!=UINT32_MAX&&shown!=screen){
            if(screen>=3u)(void)ln_lcd_startup(screen-3u);
            else (void)ln_lcd_recovery(screen);
            shown=screen;
        }
        ln_core_idle_until(ln_time_us()+1000u);
    }
}
#endif
