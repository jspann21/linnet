/* Root-aware native storage adapter. This replaces the legacy read mapper
 * only in an explicit candidate; every operation uses the recovered WAL owner. */
#include "hal/api/ata.h"
#include "link.h"
#include "hal/api/display.h"
#include "hal/arm1176/state.h"
#include "recovery.h"
#ifdef LINNET_IMAGE_OS
#include "disk_group.h"
#endif
#include "storage_schedule.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_fat.h"
static struct ln_ata_info info;
static struct ln_ata_result result;
static struct ln_fat32_config config;
static uint32_t generation,deadline,op,count,steps,deferred,frame_gaps,max_step;
/* One serialized ATA request owns this disjoint retained CPU staging. Each
 * Root-specific FAT binding registers it only while its block owner is idle. */
static uint8_t bulk_write_staging[LN_N58_WAL_RUN_PAGES*4096u] __attribute__((aligned(32)));
static uint64_t sector;
static uint8_t *buffer;
static bool started,pending,accepted,failed;
static unsigned filesystem_generation;
static int callback_status;
extern uint32_t ln_time_us(void);
static void finish(uint32_t status,uint32_t completed){
    if(status)ln_n58_recovery_os_io_fault(status,callback_status,op,count);
    result=(struct ln_ata_result){.status=status,.sectors_done=completed};
    accepted=false;pending=true;info.last_status=status;
    if(status){info.last_error=status;info.errors++;}
    if(status==LN_ATA_TIMEOUT)info.timeouts++;
    if(op==LN_ATA_READ)info.sectors_read+=completed;
    if(op==LN_ATA_WRITE)info.sectors_written+=completed;
}
void ln_ata_init(uint32_t now){
    (void)now;
    /* A software remount cannot discard retained write/DMA ownership. */
    if(started){info.failed=1;failed=true;return;}
    started=true;
    info=(struct ln_ata_info){.initializing=1,.powered=1,.media_kind=LN_ATA_MEDIA_SOLID_STATE,
        .logical_sector_bytes=512,.physical_sector_bytes=4096};
    if(!ln_n58_recovery_os_begin()){info.initializing=0;info.failed=1;failed=true;}
}
void ln_ata_recover(uint32_t now){
    (void)now;failed=true;info.failed=1;info.initializing=0;
    /* No failed write is replayed, no new lifetime overlays old buffers. The
     * accepted transfer is still drained by step before its result is retired. */
    if(accepted)ln_n58_recovery_media_cancel();
}
bool ln_ata_power_off(void){return false;}
bool ln_ata_power_on(uint32_t now){(void)now;return info.initialized&&!failed;}
bool ln_ata_start(enum ln_ata_op operation,uint64_t first,uint32_t sectors,uint8_t *data,uint32_t until){
    if(!info.initialized||info.busy||pending||accepted||failed||generation==UINT32_MAX)return false;
#ifdef LINNET_IMAGE_OS
    if(operation==LN_ATA_WRITE&&ln_n58_bulk_upload_live())return false;
#endif
    uint32_t now=ln_time_us();if((int32_t)(until-now)<=0)return false;
    /* Block quiescence requests STANDBY even for solid-state storage. Satisfy
     * that boundary with a real native FLUSH and retain power; no sleep or
     * power-off capability/state is fabricated. */
    if(operation==LN_ATA_STANDBY){
        if(first||sectors||data)return false;
        operation=LN_ATA_FLUSH;
    }
    if(operation!=LN_ATA_READ&&operation!=LN_ATA_WRITE&&operation!=LN_ATA_FLUSH){
        op=operation;info.busy=1;info.commands++;
        finish(operation==LN_ATA_WAKE?LN_ATA_OK:LN_ATA_UNSUPPORTED,0);return true;
    }
    if(operation==LN_ATA_FLUSH){if(first||sectors||data)return false;}
    else if(!sectors||sectors>(operation==LN_ATA_READ?LINNET_ATA_MAX_READ_SECTORS:8u*LN_N58_WAL_RUN_PAGES)||
        (operation==LN_ATA_WRITE&&sectors>8u&&((first&7u)||(sectors&7u)))||
        !data||first>=info.sectors||sectors>info.sectors-first)return false;
    op=operation;sector=first;count=sectors;buffer=data;deadline=until;generation++;
    info.busy=1;info.commands++;
#ifdef LINNET_IMAGE_OS
    /* FastFAT extends the private file through its normal write path. The
     * exact retained bytes already survived publication and physical readback. */
    if(operation==LN_ATA_WRITE&&ln_n58_disk_group_matches(first,sectors,data)){
        finish(LN_ATA_OK,sectors);return true;
    }
#endif
    accepted=true;return true;
}
void ln_ata_step(uint32_t now){
    if(pending)return;
    uint32_t before=ln_time_us();
    if(ln_display_busy()){
        if(!info.initialized||failed||!accepted||op!=LN_ATA_READ||
           filesystem_generation!=ln_n58_recovery_os_filesystem_generation()||
           !ln_n58_recovery_os_display_read(ln_time_us())){deferred++;return;}
    }else ln_n58_recovery_os_poll();
    steps++;
    uint64_t capacity=0;unsigned state=ln_n58_recovery_os_state(&capacity);
    if(info.initializing){
        if(state==2){info.initializing=0;info.failed=1;failed=true;info.errors++;}
        else if(state==1){
            if(!capacity||!(ln_n58_recovery_os_filesystem_config(&config)&&ln_n58_wal_fat_write_workspace(config.context,bulk_write_staging,sizeof(bulk_write_staging)))){
                info.initializing=0;info.failed=1;failed=true;info.errors++;
            }
            else{info.initializing=0;info.initialized=1;info.can_flush=1;info.sectors=capacity;}
        }
    }
    if(state==1&&info.initialized&&filesystem_generation!=ln_n58_recovery_os_filesystem_generation()){
        /* A Boot-only confirmation changed Root while every old transfer was
         * retired. Its distinct new adapter keeps old callback buffers intact. */
        if(!(ln_n58_recovery_os_filesystem_config(&config)&&ln_n58_wal_fat_write_workspace(config.context,bulk_write_staging,sizeof(bulk_write_staging)))){failed=true;info.failed=1;}
        else filesystem_generation=ln_n58_recovery_os_filesystem_generation();
    }
    if(state==2){failed=true;info.failed=1;}
    if(accepted){
        if(state==0){
            /* Namespace recovery owns the controller. Retain this accepted
             * block buffer without calling the retired/rotating FAT adapter. */
            if((int32_t)(now-deadline)>=0){
                struct ln_n58_wal_fat *retained=config.context;
                if(!retained->pending&&!retained->issued)finish(LN_ATA_TIMEOUT,0);
                else if(ln_n58_wal_fat_drain(retained)){
                    failed=true;info.failed=1;finish(LN_ATA_TIMEOUT,retained->completed);
                }
            }
            goto retired;
        }
        struct ln_n58_wal_fat *adapter=config.context;
        bool expired=(int32_t)(now-deadline)>=0;
        if(expired||failed){
            if(!adapter->issued){
                /* No new transfer after the caller's deadline, including
                 * while waiting for a lease rotation before acceptance. */
                if(!adapter->pending)finish(expired?LN_ATA_TIMEOUT:LN_ATA_IO,0);
                else if(ln_n58_wal_fat_drain(adapter)){
                    failed=true;info.failed=1;
                    finish(expired?LN_ATA_TIMEOUT:LN_ATA_IO,adapter->completed);
                }
                goto retired;
            }
            ln_n58_recovery_media_cancel();
        }
        /* Adapter keeps the exact callback identity through rotation and
         * retirement. It buffers partial-page reads and never retries errors. */
        int status=config.sectors_io(config.context,(enum ln_fat32_io)op,sector,buffer,count,generation);
        callback_status=status;
        if(status==LN_FAT32_DONE)finish(failed?LN_ATA_IO:expired?LN_ATA_TIMEOUT:LN_ATA_OK,count);
        else if(status<0||state==2){
            /* Preserve the native owner's durable partial count on failure.
             * The adapter's poison drain must finish before releasing data. */
            if(ln_n58_wal_fat_drain(adapter)){
                failed=true;info.failed=1;
                finish((int32_t)(now-deadline)>=0?LN_ATA_TIMEOUT:LN_ATA_IO,adapter->completed);
            }
        }
    }
retired:;
    uint32_t elapsed=ln_time_us()-before;if(elapsed>max_step)max_step=elapsed;
}
bool ln_ata_take(struct ln_ata_result *out){
    if(!out||!pending)return false;*out=result;pending=false;info.busy=0;buffer=0;return true;
}
void ln_ata_snapshot(struct ln_ata_info *out){if(out)*out=info;}
void ln_ata_state_snapshot(struct ln_ata_state *out){
    if(out)*out=(struct ln_ata_state){.sectors=info.sectors,.initialized=info.initialized,
        .initializing=info.initializing,.busy=info.busy,.failed=info.failed,.can_flush=info.can_flush,
        .powered=info.powered,.media_kind=info.media_kind};
}
uint32_t ln_ata_next_deadline(uint32_t now){return info.busy||info.initializing?now:UINT32_MAX;}
bool ln_n58_storage_frame_gap(uint32_t now){
    if(ln_display_busy())return false;
    if(pending||(!info.initializing&&!accepted))return true;
    uint32_t before=steps;ln_ata_step(now);if(steps!=before){frame_gaps++;return true;}
    return pending;
}
void ln_n58_storage_schedule_snapshot(uint32_t out[4]){
    out[0]=steps;out[1]=deferred;out[2]=frame_gaps;out[3]=max_step;
}
void ln_n58_storage_failure_snapshot(uint32_t out[14]){ln_n58_recovery_diagnostics(out);}
