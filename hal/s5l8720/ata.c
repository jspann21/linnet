/* Storage-block adapter for the actual native read-only NAND mapper. WRITE,
 * FLUSH and power operations are explicitly unsupported until a durable FTL
 * exists. No successful write completion or fabricated IDENTIFY is supplied. */
#include "hal/api/ata.h"
#include "hal/api/display.h"
#include "nand_read.h"
#include "storage_schedule.h"
#include "targets/nano4g-n58s/motion.h"
#include "boot_settings.h"
#include "hal/arm1176/state.h"
#include "boot/include/linnet_boot.h"
#include "linnet_build.h"
static struct ln_ata_info info;
static struct ln_ata_result result;
static bool pending;
static uint32_t steps,deferred,frame_gaps,max_step_us;
/* Preserve the first failed read across the block layer's mapper retry.
 * Numeric diagnostics only; no media bytes or attached-unit constants. */
static uint32_t read_failure[14],read_first,read_count,read_started,read_buffer;
extern uint32_t ln_time_us(void);
static void retain_progress(unsigned stage,uint32_t now){
    /* Bind the last native storage boundary to this executable. SRAM can
     * inspect it after a stopped RAM run; it grants no flash authority. */
    static const uint8_t magic[8]={'L','N','N','4','S','T','G','1'};
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    uint8_t wire[128]={0};struct ln_n58_reader_status reader;
    ln_n58_reader_snapshot(&reader);
    const uint32_t words[]={stage,now,info.initialized,info.initializing,info.busy,
        info.commands,info.sectors_read,reader.phase,reader.error,reader.completed,
        reader.hardware_status,read_first,read_count,read_buffer};
    for(unsigned n=0;n<8u;n++)wire[n]=magic[n];
    for(unsigned n=0;n<32u;n++)wire[8u+n]=build[n];
    for(unsigned n=0;n<14u;n++)for(unsigned j=0;j<4u;j++)wire[40u+4u*n+j]=(uint8_t)(words[n]>>(8u*j));
    uint32_t crc=ln_crc32(wire,124u);
    for(unsigned j=0;j<4u;j++)wire[124u+j]=(uint8_t)(crc>>(8u*j));
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x280u);
    for(unsigned n=0;n<8u;n++)saved[n]=0;
    for(unsigned n=8u;n<128u;n++)saved[n]=wire[n];
    ln_arm1176_barrier();
    for(unsigned n=0;n<8u;n++)saved[n]=wire[n];
    ln_arm1176_barrier();
}
static uint32_t map_error(uint32_t error){
    return error==LN_N58_READ_OK?LN_ATA_OK:error==LN_N58_READ_TIMEOUT?LN_ATA_TIMEOUT:
        error==LN_N58_READ_CANCELED?LN_ATA_CANCELED:LN_ATA_IO;
}
void ln_ata_init(uint32_t now){
    info=(struct ln_ata_info){.initializing=1,.powered=1,.media_kind=LN_ATA_MEDIA_SOLID_STATE,
        .logical_sector_bytes=512,.physical_sector_bytes=4096};pending=false;
    uint32_t mapping_budget=120000000u;
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
    mapping_budget=900000000u; /* Complete factory search and raw free-page audit, one page per poll. */
#endif
    if(!ln_n58_reader_init(now,mapping_budget)){info.initializing=0;info.failed=1;info.errors++;}
}
void ln_ata_recover(uint32_t now){
    ln_n58_reader_cancel();uint32_t status,completed;
    (void)ln_n58_reader_take(&status,&completed);ln_ata_init(now);
}
bool ln_ata_power_off(void){return false;}
bool ln_ata_power_on(uint32_t now){(void)now;return info.initialized&&!info.sleeping;}
bool ln_ata_start(enum ln_ata_op op,uint64_t lba,uint32_t sectors,uint8_t *buffer,uint32_t deadline){
    if(!info.initialized||info.busy||pending)return false;
    extern uint32_t ln_time_us(void);uint32_t now=ln_time_us();
    int32_t delay=(int32_t)(deadline-now);
    if(op!=LN_ATA_READ){
        result=(struct ln_ata_result){.status=op==LN_ATA_WAKE?LN_ATA_OK:LN_ATA_UNSUPPORTED};
        pending=true;info.busy=1;info.commands++;return true;
    }
    if(delay<=0||!ln_n58_reader_start(lba,sectors,buffer,now,
        (uint32_t)delay>30000000u?30000000u:(uint32_t)delay))return false;
    read_first=(uint32_t)lba;read_count=sectors;read_started=now;read_buffer=(uint32_t)(uintptr_t)buffer;
    info.busy=1;info.commands++;return true;
}
void ln_ata_step(uint32_t now){
#ifdef LINNET_N58_BOOT_SETTINGS_CANDIDATE
    if(info.initialized&&!info.busy&&!pending)ln_n58_boot_settings_poll();
#endif
    if(pending)return;
    /* A mapping/data page includes synchronous NAND/ECC work. The native
     * panel needs short foreground slices to meet its 400 ms frame deadline;
     * let an in-flight CPU frame drain before starting another page. Request
     * deadlines keep advancing, so this never fabricates storage progress. */
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(ln_display_busy()||(motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK)){
        deferred++;return;
    }
    uint32_t started=ln_time_us();
    if(info.initializing||info.busy)retain_progress(1u,started);
    ln_n58_reader_poll(now);
    if(info.initializing||info.busy)retain_progress(2u,ln_time_us());
    if(info.initializing||info.busy)steps++;
    uint32_t elapsed=ln_time_us()-started;if(elapsed>max_step_us)max_step_us=elapsed;
    struct ln_n58_reader_status reader;ln_n58_reader_snapshot(&reader);
    if(info.initializing){
        if(reader.phase==LN_N58_READER_READY){info.initializing=0;info.initialized=1;info.sectors=reader.sectors;}
        else if(reader.phase==LN_N58_READER_FAILED){info.initializing=0;info.failed=1;info.errors++;}
    }
    uint32_t status,completed;
    if(info.busy&&ln_n58_reader_take(&status,&completed)){
        if(status&&!read_failure[0]){
            const uint32_t values[]={1u,read_first,read_count,completed,status,
                reader.hardware_status,reader.phase,reader.volume_phase,reader.volume_error,
                reader.epoch,read_buffer,ln_time_us()-read_started,info.commands,info.sectors_read};
            for(unsigned n=0;n<14u;n++)read_failure[n]=values[n];
        }
        result=(struct ln_ata_result){.status=map_error(status),.sectors_done=completed};
        info.sectors_read+=completed;info.last_status=result.status;
        if(result.status){info.errors++;info.last_error=result.status;}
        pending=true;
    }
}
bool ln_ata_take(struct ln_ata_result *out){
    if(!out||!pending)return false;
    *out=result;pending=false;info.busy=0;info.last_status=result.status;return true;
}
void ln_ata_snapshot(struct ln_ata_info *out){if(out)*out=info;}
void ln_ata_state_snapshot(struct ln_ata_state *out){
    if(out)*out=(struct ln_ata_state){.sectors=info.sectors,.initialized=info.initialized,
        .initializing=info.initializing,.busy=info.busy,.failed=info.failed,.powered=info.powered,
        .media_kind=info.media_kind};
}
uint32_t ln_ata_next_deadline(uint32_t now){return info.busy||info.initializing?now:UINT32_MAX;}
bool ln_n58_storage_frame_gap(uint32_t now){
    if(ln_display_busy())return false;
    if(pending||(!info.initializing&&!info.busy))return true;
    uint32_t before=steps;ln_ata_step(now);
    if(steps!=before){frame_gaps++;return true;}
    return pending||(!info.initializing&&!info.busy);
}
void ln_n58_storage_schedule_snapshot(uint32_t words[4]){
    words[0]=steps;words[1]=deferred;words[2]=frame_gaps;words[3]=max_step_us;
}
void ln_n58_storage_failure_snapshot(uint32_t words[14]){
    for(unsigned n=0;n<14u;n++)words[n]=read_failure[n];
}
#if !defined(LINNET_PROFILE_RELEASE)
void ln_ata_diagnostics(uint32_t out[24]){for(unsigned n=0;n<24;n++)out[n]=0;}
void ln_ata_capabilities(uint32_t out[16]){for(unsigned n=0;n<16;n++)out[n]=0;out[0]=info.initialized;out[1]=info.media_kind;}
void ln_ata_clock_diagnostics(uint32_t out[8]){for(unsigned n=0;n<8;n++)out[n]=0;}
void ln_ata_performance(uint32_t out[16]){for(unsigned n=0;n<16;n++)out[n]=0;out[0]=info.commands;out[1]=info.sectors_read;out[2]=info.errors;}
#endif
