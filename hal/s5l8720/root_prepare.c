#include "root_prepare.h"
#ifdef LINNET_N58_ROOT_PREPARE_CANDIDATE
#include "linnet_root_prepare.h"
#include "hal/api/display.h"
#include "hal/api/core.h"
#include "os_usb.h"
#include "nand_read.h"
#include "services/storage/storage.h"
#include "targets/nano4g-n58s/motion.h"
#include "targets/nano4g-n58s/bootstrap/volume_boot.h"
#include "targets/nano4g-n58s/bootstrap/volume_evidence.h"
#include "targets/nano4g-n58s/bootstrap/initial_quarantine.h"
#include "targets/nano4g-n58s/bootstrap/boot_page.h"
#include "targets/nano4g-n58s/bootstrap/recovery_installation.h"
#include "targets/nano4g-n58s/bootstrap/recovery_file.h"
#include "targets/nano4g-n58s/bootstrap/recovery_pins.h"
#include "targets/nano4g-n58s/bootstrap/media_page.h"
#include "targets/nano4g-n58s/bootstrap/initial_parameters.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
#include "linnet_build.h"
#include "targets/nano4g-n58s/bootstrap/volume_initial_relocation.h"
static const uint8_t initial_plan_build[32]=LINNET_BUILD_ID_BYTES;
#endif
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
#include "targets/nano4g-n58s/bootstrap/volume_initial_commission.h"
#if !defined(LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE)
#error "Fixed commissioning requires its isolated native plan role, without Root publication"
#endif
static bool commission_requested,commission_start_attempted;
static unsigned commission_error;
static void commission_poll(void);
/* Distinct immutable data record; ordinary preparation images have none.
 * Volatile loads retain the complete record independently of literal pools. */
static const volatile uint32_t commission_abi[6]={0x344e4e4cu,0x314d4349u,1u,24u,0x344e4e4cu,0x444e4543u};
static bool commission_abi_valid(void){
    return commission_abi[0]==0x344e4e4cu&&commission_abi[1]==0x314d4349u&&
        commission_abi[2]==1u&&commission_abi[3]==24u&&commission_abi[4]==0x344e4e4cu&&commission_abi[5]==0x444e4543u;
}
#endif
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
#include "memory_layout.h"
#include "targets/nano4g-n58s/bootstrap/native_boot_handoff.h"
#endif
extern uint32_t ln_n58_volume_source_epoch(void);
extern bool ln_n58_nand_dma_idle(void);
enum {OFF,WAIT_STORAGE,OPEN_FILE,OPEN_POLL,READ_FILE,READ_POLL,ADMISSION,BOOT_SCAN,ENCODE,READY,DRAIN,FAILED,
    OPEN_OS,OPEN_OS_POLL,READ_OS,READ_OS_POLL,VERIFY_OS,
    PROVISIONAL_BEGIN,PROVISIONAL_FILE,PROVISIONAL_FIRST,PROVISIONAL_SECOND,PROVISIONAL_FINISH,
    INITIAL_FILES_OPEN,INITIAL_FILES_OPEN_POLL,INITIAL_FILES_READ,INITIAL_FILES_READ_POLL,
    INITIAL_PLAN_BEGIN,INITIAL_PLAN_POLL,INITIAL_PLAN_FINISH};
enum {FILE_OWNER=0x52545052u};
static struct {
    struct ln_n58_recovery_installation installation;
    struct ln_n58_initial_parameters parameters;
    uint8_t parameter_wire[512];
    struct ln_n58_recovery_root root;
    struct ln_fat32_file file;
    struct ln_sha256 prefix_hash,physical_hash;
    _Alignas(32) uint8_t evidence[1024],raw[4352],logical[1536],payload[4096],projection[4096],frame[1536];
    uint8_t resume_frame[3][1536];
    uint8_t ids[64],physical_sha256[4][32];
    uint8_t quarantine_observation[256];
    /* Read-only Root-absent placement evidence. This private provisional map
     * is never a selected Root, OPEN map, registered writer pin set or lease. */
    struct ln_n58_recovery_file provisional_file;
    struct ln_n58_recovery_slice provisional_slices[1024];
    struct ln_n58_recovery_reference provisional_reference;
    struct ln_n58_recovery_pins provisional_pins;
    struct ln_sha256 provisional_hash;
    uint8_t provisional_map[LN_N58_RECOVERY_MAP_MAX],provisional_report[352],provisional_nonce[32];
    _Alignas(32) uint8_t provisional_again[4352];
    unsigned provisional_index,provisional_copied,provisional_corrected;
    uint64_t provisional_partition,provisional_sectors;
    uint32_t provisional_mount_epoch;
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    struct ln_n58_relocation_files initial_files;
    struct ln_n58_relocation_inputs initial_inputs;
    _Alignas(8) struct ln_n58_relocation_work initial_plan;
    struct ln_n58_relocation_result initial_result;
    struct ln_sha256 initial_file_hash;
    uint8_t initial_plan_frame[1536];
    uint8_t initial_successor_wire[4160],initial_files_wire[512];
    unsigned initial_file_index,initial_file_offset,initial_file_chunk;
#endif
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
    struct ln_fat32_file os_file;
    struct ln_image_info os_image;
    uint8_t os_sha256[32];
#endif
} work __attribute__((section(".recovery_native"),aligned(32)));
_Static_assert(sizeof(work)<=0x100000u,"Root preparation exceeds existing recovery reservation");
static uint32_t phase,error,epoch,bank,page,reads,offset,chunk,usb_bytes,frame_member=UINT32_MAX;
static bool started,in_poll;
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
static bool work_initialized;
#endif
static uint32_t resume_mask;
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
static uint8_t *const image=(uint8_t *)(uintptr_t)LN_N58_RECOVERY_IMAGE_START;
static uint8_t *const os_image=(uint8_t *)(uintptr_t)0x08800000u;
static unsigned os_offset,os_chunk;
#else
static uint8_t *const image=(uint8_t *)(uintptr_t)0x08800000u;
#endif
/* Volatile reads keep this data record bindable even with whole-program
 * optimization. The Windows consumer changes this one validated record; every
 * executable byte outside it stays pinned by its selected package. */
static const volatile uint8_t parameter_wire[512] __attribute__((aligned(4)))=LINNET_ROOT_PARAMETERS;
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
static struct {uint32_t phase,error,member,status,verified,epoch;uint8_t digest[32];bool started;} publication;
static void publish_poll(void);
#endif
static bool same(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool fill(const uint8_t *p,unsigned n,uint8_t value){for(unsigned j=0;j<n;j++)if(p[j]!=value)return false;return true;}
static void fail(unsigned why){error=why;ln_storage_media_cancel(FILE_OWNER);phase=DRAIN;}
/* The ordinary OS mount owns these files. Bootstrap/Recovery's separate FAT
 * scanner is not running here. Convert its actual admitted media-relative
 * INTERNAL512 partition once, using this same native reader's outer window. */
static bool provisional_partition(uint64_t *first,uint64_t *sectors){
    struct ln_storage_readonly_volume mounted;
    struct ln_n58_reader_status reader;ln_n58_reader_snapshot(&reader);
    if(!ln_storage_readonly_volume(&mounted)||reader.phase!=LN_N58_READER_READY||reader.error||
       (uint64_t)reader.media_start!=(uint64_t)work.root.state.media_first_page*8u||
       (uint64_t)reader.sectors!=(uint64_t)work.root.state.media_pages*8u||
       mounted.disk_sectors!=reader.sectors||mounted.partition>=reader.sectors||
       !mounted.sectors||mounted.sectors>reader.sectors-mounted.partition)return false;
    uint64_t partition=(uint64_t)reader.media_start+mounted.partition;
    if(work.provisional_mount_epoch&&(work.provisional_mount_epoch!=mounted.mount_epoch||
       work.provisional_partition!=partition||work.provisional_sectors!=mounted.sectors))return false;
    work.provisional_mount_epoch=mounted.mount_epoch;work.provisional_partition=partition;
    work.provisional_sectors=mounted.sectors;*first=partition;*sectors=mounted.sectors;return true;
}
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
static bool initial_file_size(unsigned index,unsigned bytes){
    if(!bytes||bytes>0x400000u)return false;
    if(index==1u||index==2u||index==4u)return bytes==0x400000u;
    if(index==3u)return bytes==work.installation.recovery_bytes;
    if(index==5u||index==6u||index==7u)return bytes==512u;
    if(index==8u)return bytes==65536u;
    return index==0u;
}
static bool initial_files_live(void){
    uint64_t first,sectors;
    return epoch==ln_n58_volume_source_epoch()&&ln_n58_nand_dma_idle()&&
        provisional_partition(&first,&sectors);
}
#endif
/* Each callback follows bounded SHA/CRC/descriptor-scan progress. Keep the
 * read-only verification observable without extending a stalled NAND lease
 * or admitting another storage operation recursively. */
static void verification_progress(void *context){
    (void)context;ln_core_watchdog_feed();(void)ln_n58_os_usb_poll();
}
bool ln_n58_root_prepare_begin(unsigned size){
    if(started||(size!=512u&&size!=4096u))return false;
    started=true;usb_bytes=size;phase=WAIT_STORAGE;return true;
}
static void poll(void){
    if(phase==OFF||phase==READY||phase==FAILED)return;
    if(phase==DRAIN){if(ln_storage_media_poll_deferred(FILE_OWNER,0,0))phase=FAILED;return;}
    if(ln_display_busy())return;
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK)return;
    if(phase==WAIT_STORAGE){
        if(!ln_storage_mounted()||ln_storage_busy())return;
        uint8_t *p=(uint8_t *)&work;for(unsigned n=0;n<sizeof(work);n++)p[n]=0;
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
        work_initialized=true;
#endif
        for(unsigned n=0;n<512;n++)work.parameter_wire[n]=parameter_wire[n];
        if(!ln_n58_initial_parameters_decode(work.parameter_wire,true,&work.parameters)){
            fail(1);return;
        }
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
        if(!work.parameters.initial_os){fail(1);return;}
#else
        if(work.parameters.initial_os){fail(1);return;}
#endif
        work.installation=work.parameters.installation;
        phase=OPEN_FILE;
    }
    if(phase==OPEN_FILE){
        int result=ln_storage_media_open("/.LINNET/RECOVERY.LOS",FILE_OWNER);
        if(!result)return;if(result<0){fail(2);return;}phase=OPEN_POLL;return;
    }
    if(phase==OPEN_POLL){
        int result=ln_storage_media_poll_deferred(FILE_OWNER,&work.file,0);
        if(!result)return;if(result<0||work.file.size!=work.installation.recovery_bytes){fail(3);return;}
        phase=READ_FILE;
    }
    if(phase==READ_FILE){
        if(offset==work.file.size){
            struct ln_image_info info;
            if(!ln_n58_recovery_installation_image(&work.installation,image,offset,&info)){fail(4);return;}
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
            phase=OPEN_OS;return;
#else
            phase=ADMISSION;
#endif
        }else{
            chunk=work.file.size-offset;if(chunk>4096u)chunk=4096u;
            int result=ln_storage_media_read(&work.file,offset,image+offset,chunk,FILE_OWNER);
            if(!result)return;if(result<0){fail(5);return;}phase=READ_POLL;return;
        }
    }
    if(phase==READ_POLL){
        uint32_t count=0;int result=ln_storage_media_poll_deferred(FILE_OWNER,0,&count);
        if(!result)return;if(result<0||count!=chunk){fail(6);return;}
        offset+=chunk;phase=READ_FILE;return;
    }
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
    if(phase==OPEN_OS){
        int result=ln_storage_media_open("/.LINNET/OS0.LOS",FILE_OWNER);
        if(!result)return;if(result<0){fail(17);return;}phase=OPEN_OS_POLL;return;
    }
    if(phase==OPEN_OS_POLL){
        int result=ln_storage_media_poll_deferred(FILE_OWNER,&work.os_file,0);
        if(!result)return;
        if(result<0||work.os_file.size!=LINNET_OS_CAPACITY||
           (work.os_file.attributes&0x19u)||work.parameters.os_bytes>work.os_file.size){fail(17);return;}
        phase=READ_OS;return;
    }
    if(phase==READ_OS){
        if(os_offset==work.parameters.os_bytes){phase=VERIFY_OS;return;}
        os_chunk=work.parameters.os_bytes-os_offset;if(os_chunk>4096u)os_chunk=4096u;
        int result=ln_storage_media_read(&work.os_file,os_offset,os_image+os_offset,os_chunk,FILE_OWNER);
        if(!result)return;if(result<0){fail(18);return;}phase=READ_OS_POLL;return;
    }
    if(phase==READ_OS_POLL){
        uint32_t count=0;int result=ln_storage_media_poll_deferred(FILE_OWNER,0,&count);
        if(!result)return;if(result<0||count!=os_chunk){fail(18);return;}
        os_offset+=os_chunk;phase=READ_OS;return;
    }
    if(phase==VERIFY_OS){
        struct ln_sha256 sha;ln_sha256_init(&sha);
        ln_sha256_update_progress(&sha,os_image,work.parameters.os_bytes,verification_progress,0);
        ln_sha256_finish(&sha,work.os_sha256);
        const struct ln_image_policy policy={.target=1285,.allowed_profiles=1,
            .ram_start=LINNET_LOAD_ADDRESS,.ram_size=LINNET_OS_CAPACITY-128u};
        if(!same(work.os_sha256,work.parameters.os_sha256,32)||
           ln_image_validate_progress(os_image,work.parameters.os_bytes,&policy,&work.os_image,verification_progress,0)!=LINNET_IMAGE_OK||
           !ln_n58_native_boot_image_capable_progress(os_image,work.parameters.os_bytes,verification_progress,0)){fail(19);return;}
        phase=ADMISSION;
    }
#endif
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    if(phase>=INITIAL_FILES_OPEN&&phase<=INITIAL_PLAN_FINISH){
        if(epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle()){fail(25);return;}
    }
    if(phase==INITIAL_FILES_OPEN){
        if(!initial_files_live()){fail(25);return;}
        if(work.initial_file_index==LN_N58_RELOCATION_FILES){
            if(!ln_n58_relocation_files_seal(&work.initial_files)){fail(25);return;}
            phase=INITIAL_PLAN_BEGIN;return;
        }
        const char *name=ln_n58_relocation_file_name(work.initial_file_index);char path[40]="/.LINNET/";
        if(!name){fail(25);return;}
        unsigned n=0;while(name[n]&&n<sizeof(path)-10u){path[9u+n]=name[n];n++;}
        if(name[n]){fail(25);return;}path[9u+n]=0;
        int result=ln_storage_media_open(path,FILE_OWNER);
        if(!result)return;if(result<0){fail(25);return;}phase=INITIAL_FILES_OPEN_POLL;return;
    }
    if(phase==INITIAL_FILES_OPEN_POLL){
        int result=ln_storage_media_poll_deferred(FILE_OWNER,&work.file,0);
        if(!result)return;
        if(result<0||work.file.epoch!=work.initial_files.mount_epoch||(work.file.attributes&0x19u)||
           !initial_file_size(work.initial_file_index,work.file.size)){fail(25);return;}
        work.initial_files.file[work.initial_file_index].bytes=work.file.size;
        work.initial_file_offset=0;ln_sha256_init(&work.initial_file_hash);phase=INITIAL_FILES_READ;return;
    }
    if(phase==INITIAL_FILES_READ){
        if(work.initial_file_offset==work.file.size){
            ln_sha256_finish(&work.initial_file_hash,work.initial_files.file[work.initial_file_index].sha256);
            if(work.initial_file_index==3u&&!same(work.initial_files.file[3].sha256,work.installation.recovery_sha256,32)){fail(25);return;}
            work.initial_file_index++;phase=INITIAL_FILES_OPEN;return;
        }
        work.initial_file_chunk=work.file.size-work.initial_file_offset;
        if(work.initial_file_chunk>sizeof(work.projection))work.initial_file_chunk=sizeof(work.projection);
        int result=ln_storage_media_read(&work.file,work.initial_file_offset,work.projection,work.initial_file_chunk,FILE_OWNER);
        if(!result)return;if(result<0){fail(25);return;}phase=INITIAL_FILES_READ_POLL;return;
    }
    if(phase==INITIAL_FILES_READ_POLL){
        uint32_t count=0;int result=ln_storage_media_poll_deferred(FILE_OWNER,0,&count);
        if(!result)return;if(result<0||count!=work.initial_file_chunk){fail(25);return;}
        ln_sha256_update(&work.initial_file_hash,work.projection,count);
        work.initial_file_offset+=count;phase=INITIAL_FILES_READ;return;
    }
    if(phase==INITIAL_PLAN_BEGIN){
        if(!initial_files_live()){fail(26);return;}
        work.initial_inputs=(struct ln_n58_relocation_inputs){.epoch=epoch,.mount_epoch=work.provisional_mount_epoch,
            .root=&work.root,.installation=&work.installation,.capture=&work.provisional_file.capture,
            .reference=&work.provisional_reference,.pins=&work.provisional_pins,.map=work.provisional_map,
            .placement=work.provisional_report,.admission=work.evidence,.parameters=work.parameter_wire,
            .initializer_build_id=initial_plan_build,.boot_sha256=work.physical_sha256,.chip_ids=work.ids};
        if(!ln_n58_volume_relocation_begin(&work.initial_plan,&work.initial_inputs)){fail(26);return;}
        phase=INITIAL_PLAN_POLL;return;
    }
    if(phase==INITIAL_PLAN_POLL){
        if(!ln_n58_volume_relocation_poll(&work.initial_plan)){fail(26);return;}
        if(work.initial_plan.phase==LN_N58_RELOCATION_DRAFT)phase=INITIAL_PLAN_FINISH;
        else if(work.initial_plan.phase==LN_N58_RELOCATION_FAILED)fail(26);
        return;
    }
    if(phase==INITIAL_PLAN_FINISH){
        if(!initial_files_live()||!ln_n58_volume_relocation_finish(&work.initial_plan,&work.initial_files,&work.initial_result)||
           !ln_n58_initial_witness_encode(&work.initial_result.witness,0,work.initial_plan_frame)){fail(27);return;}
        uint8_t *v=work.initial_successor_wire;const uint8_t magic[8]={'L','N','N','4','V','F','P','1'};
        for(unsigned n=0;n<8;n++)v[n]=magic[n];ln_write_le32(v+8,1);ln_write_le32(v+12,4160);
        const struct ln_n58_vfl_prepared *p=&work.initial_result.successor;
        for(unsigned n=0;n<4096;n++)v[16+n]=p->data[n];
        for(unsigned n=0;n<10;n++)v[4112+n]=p->metadata[n];v[4122]=v[4123]=0;
        const uint32_t words[]={p->source_crc,p->factory_seal,p->source_row,p->destination_row,
            p->failed_physical,p->replacement_physical,p->erase_required,p->seal};
        for(unsigned n=0;n<8;n++)ln_write_le32(v+4124+4u*n,words[n]);ln_write_le32(v+4156,ln_crc32(v,4156));
        uint8_t *f=work.initial_files_wire;const uint8_t fm[8]={'L','N','N','4','F','I','P','1'};
        for(unsigned n=0;n<8;n++)f[n]=fm[n];ln_write_le32(f+8,1);ln_write_le32(f+12,512);
        ln_write_le32(f+16,work.initial_files.epoch);ln_write_le32(f+20,work.initial_files.mount_epoch);
        for(unsigned n=0;n<32;n++){
            f[24+n]=work.initial_files.proposal_sha256[n];f[56+n]=work.initial_files.mount_nonce[n];
            f[88+n]=work.initial_files.initializer_build_id[n];f[444+n]=work.initial_files.inventory_sha256[n];
            f[476+n]=work.initial_files.seal[n];
        }
        for(unsigned k=0;k<9;k++){
            ln_write_le32(f+120+36u*k,work.initial_files.file[k].bytes);
            for(unsigned n=0;n<32;n++)f[124+36u*k+n]=work.initial_files.file[k].sha256[n];
        }ln_write_le32(f+508,ln_crc32(f,508));
        phase=READY;return;
    }
#endif
    if(phase>=ADMISSION&&ln_storage_busy())return;
    if(phase==ADMISSION){
        epoch=ln_n58_volume_source_epoch();if(!epoch)return;
        if(!ln_n58_volume_boot_admit(epoch,work.ids)||!ln_n58_volume_evidence(epoch,work.evidence)){fail(7);return;}
        struct ln_n58_reader_status reader;ln_n58_reader_snapshot(&reader);
        if(reader.phase!=LN_N58_READER_READY||!reader.media_start||!reader.sectors||
           (reader.media_start&7u)||(reader.sectors&7u)){fail(8);return;}
        struct ln_n58_journal_root *r=&work.root.state;
        r->generation=r->membership_generation=1;r->phase=LN_N58_JOURNAL_ROOT_STABLE;r->victim=UINT32_MAX;
        r->physical_blocks=ln_read_le32(work.evidence+28);r->physical_bytes=ln_read_le32(work.evidence+32);
        r->usable=ln_read_le32(work.evidence+36);r->control_usn=ln_read_le32(work.evidence+48);
        r->data_sequence=ln_read_le32(work.evidence+56);r->media_first_page=reader.media_start/8u;r->media_pages=reader.sectors/8u;
        r->primary_bank=0;r->apple_bank=1;for(unsigned n=0;n<3;n++){r->anchor_bank[n]=n+1;r->controls[n]=ln_read_le16(work.evidence+64+2*n);}
        for(unsigned ce=0;ce<4;ce++){
            r->parity[ce]=work.evidence[72+ce];
            for(unsigned n=0;n<12;n++)r->chip_id[ce][n]=work.ids[16*ce+4+n];
            for(unsigned n=0;n<32;n++){r->vfl_sha256[ce][n]=work.evidence[176+32*ce+n];r->factory_sha256[ce][n]=work.evidence[304+32*ce+n];}
        }
        for(unsigned n=0;n<32;n++){
            r->context_sha256[n]=work.evidence[80+n];r->apple_sha256[n]=work.installation.apple_sha256[n];
            r->bootstrap_sha256[n]=work.parameters.desired_sha256[n];r->installation_id[n]=work.installation.id[n];
            work.root.recovery_build[n]=work.installation.recovery_build[n];work.root.recovery_sha256[n]=work.installation.recovery_sha256[n];
        }
        r->apple_bytes=work.parameters.apple_bytes;r->bootstrap_bytes=work.parameters.desired_bytes;
        ln_boot_state_init(&r->boot,LINNET_BOOT_NO_SLOT);
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
        /* This is an unconfirmed proposal from exact native readback. No slot
         * execution or HEALTHY claim is made by initial Root publication. */
        r->slot_bytes[0]=work.parameters.os_bytes;
        for(unsigned n=0;n<32;n++){r->slot_build[0][n]=work.os_image.build_id[n];r->slot_sha256[0][n]=work.os_sha256[n];}
        if(!ln_boot_offer_candidate(&r->boot,0)){fail(19);return;}
#endif
        work.root.wal_abi=work.installation.wal_abi;work.root.pin_policy=work.installation.pin_policy;
        work.root.recovery_bytes=work.installation.recovery_bytes;work.root.native_ownership=LN_N58_RECOVERY_NATIVE_CLOSED;
        work.root.usb_logical_bytes=usb_bytes;
        ln_sha256_init(&work.prefix_hash);ln_sha256_init(&work.physical_hash);phase=BOOT_SCAN;return;
    }
    if(phase==BOOT_SCAN){
        if(epoch!=ln_n58_volume_source_epoch()||!ln_n58_volume_boot_read(epoch,bank,page,work.raw)){fail(9);return;}
        reads+=2;unsigned physical=work.root.state.physical_bytes;
        ln_sha256_update(&work.physical_hash,work.raw,physical);
        unsigned bytes=bank?work.parameters.apple_bytes:work.parameters.current_bytes,rows=(bytes+1535u)/1536u;
        if(bank&&page>=rows){
            if(!fill(work.raw,physical,255)){
                /* Resume only a complete pristine first record of this exact
                 * initial transaction. Unknown/torn/later rows still refuse;
                 * they are never erased or classified from host assertions. */
                if(page!=rows||ln_n58_boot_page_decode(work.raw,physical,false,work.logical)!=0){fail(10);return;}
                for(unsigned n=0;n<1536;n++)work.resume_frame[bank-1u][n]=work.logical[n];
                resume_mask|=1u<<(bank-1u);
            }
        }
        else{
            if(ln_n58_boot_page_decode(work.raw,physical,false,work.logical)!=0){fail(11);return;}
            unsigned at=page*1536u,count=at<bytes?bytes-at:0;if(count>1536u)count=1536u;
            if(!fill(work.logical+count,1536u-count,0)){fail(12);return;}
            if(count)ln_sha256_update(&work.prefix_hash,work.logical,count);
        }
        if(++page<128u)return;
        uint8_t digest[32];ln_sha256_finish(&work.prefix_hash,digest);
        if(!same(digest,bank?work.installation.apple_sha256:work.parameters.current_sha256,32)){fail(13);return;}
        ln_sha256_finish(&work.physical_hash,work.physical_sha256[bank]);page=0;
        if(++bank<4){ln_sha256_init(&work.prefix_hash);ln_sha256_init(&work.physical_hash);return;}
        phase=ENCODE;
    }
    if(phase==ENCODE){
        if(epoch!=ln_n58_volume_source_epoch()){fail(14);return;}
        struct ln_n58_journal_root *r=&work.root.state;struct ln_sha256 hash;uint8_t seed[32];
        ln_sha256_init(&hash);ln_sha256_update(&hash,work.parameter_wire+104,256);ln_sha256_update(&hash,work.parameters.desired_sha256,32);
        ln_sha256_update(&hash,r->context_sha256,32);ln_sha256_update(&hash,r->vfl_sha256[0],128);ln_sha256_update(&hash,r->factory_sha256[0],128);
        uint8_t view[12];ln_write_le32(view,r->media_first_page);ln_write_le32(view+4,r->media_pages);ln_write_le32(view+8,usb_bytes);
        ln_sha256_update(&hash,view,12);ln_sha256_finish(&hash,seed);
#ifdef LINNET_N58_INITIAL_OS_CANDIDATE
        ln_sha256_init(&hash);ln_sha256_update(&hash,seed,32);ln_sha256_update(&hash,work.os_sha256,32);
        uint8_t size[4];ln_write_le32(size,work.parameters.os_bytes);ln_sha256_update(&hash,size,4);ln_sha256_finish(&hash,seed);
#endif
        for(unsigned n=0;n<32;n++)r->operation_id[n]=r->semantic_id[n]=seed[n];
        if(!ln_n58_recovery_root_encode(&work.root,work.payload,work.projection)){fail(15);return;}
        uint8_t proposal_sha256[32];
        ln_sha256_init(&hash);ln_sha256_update(&hash,work.payload,4096);ln_sha256_finish(&hash,proposal_sha256);
        if(!ln_n58_volume_initial_quarantine_observe(epoch,&work.root,work.evidence,
                proposal_sha256,work.quarantine_observation)){fail(7);return;}
        for(unsigned member=0;member<3;member++)if(resume_mask&(1u<<member)){
            if(!ln_n58_recovery_root_frame_encode(work.payload,member,work.frame,work.projection)||
               !same(work.frame,work.resume_frame[member],1536)){fail(16);return;}
        }
        /* A partial initial namespace retains its existing strict resume path.
         * Only genuinely Root-absent, all-FF tails may enter this observation. */
        phase=resume_mask?READY:PROVISIONAL_BEGIN;return;
    }
    if(phase>=PROVISIONAL_BEGIN&&phase<=PROVISIONAL_FINISH){
        if(resume_mask||epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle()){fail(20);return;}
    }
    if(phase==PROVISIONAL_BEGIN){
        uint64_t first,sectors;uint8_t evidence[1024],ids[64],proposal[32];
        struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,work.payload,4096);ln_sha256_finish(&hash,proposal);
        if(!ln_n58_volume_evidence(epoch,evidence)||!same(evidence,work.evidence,1024)||
           !ln_n58_volume_boot_admit(epoch,ids)||!same(ids,work.ids,64)||
           !provisional_partition(&first,&sectors)){fail(20);return;}
        static const uint8_t domain[8]={'L','N','N','4','R','P','O','1'};
        ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);ln_sha256_update(&hash,proposal,32);
        ln_sha256_update(&hash,work.evidence,1024);ln_sha256_update(&hash,work.physical_sha256[0],128);
        ln_sha256_finish(&hash,work.provisional_nonce);
        if(!ln_n58_recovery_file_proposal_begin(&work.provisional_file,&work.root,&work.installation,
                work.provisional_nonce,epoch,first,sectors,work.provisional_slices,1024,work.provisional_map)){fail(21);return;}
        phase=PROVISIONAL_FILE;return;
    }
    if(phase==PROVISIONAL_FILE){
        struct ln_n58_recovery_file *file=&work.provisional_file;
        ln_n58_recovery_file_poll(file);
        if(file->unsafe_latched||!ln_n58_nand_dma_idle()||file->phase==LN_N58_RFILE_FAILED){fail(21);return;}
        if(file->phase!=LN_N58_RFILE_READY)return;
        if(!file->capture.provisional||!file->capture.complete||file->capture.active||file->capture.error){fail(21);return;}
        work.provisional_reference.bytes=file->table_bytes;
        work.provisional_reference.fragments=(file->table_bytes+1403u)/1404u;
        struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,work.provisional_map,file->table_bytes);
        ln_sha256_finish(&hash,work.provisional_reference.sha256);
        if(!ln_n58_recovery_map_validate(&file->capture.policy,work.provisional_map,file->table_bytes,
                work.provisional_reference.sha256)){fail(22);return;}
        ln_sha256_init(&work.provisional_hash);phase=PROVISIONAL_FIRST;return;
    }
    if(phase==PROVISIONAL_FIRST||phase==PROVISIONAL_SECOND){
        const struct ln_n58_recovery_capture *c=&work.provisional_file.capture;
        if(work.provisional_index==c->count){phase=PROVISIONAL_FINISH;return;}
        struct ln_n58_recovery_slice slice;
        if(!ln_n58_recovery_map_slice(work.provisional_map,work.provisional_reference.bytes,work.provisional_index,&slice)||
           !same(&slice,c->slices+work.provisional_index,sizeof(slice))||
           work.provisional_copied>work.installation.recovery_bytes||
           slice.bytes>work.installation.recovery_bytes-work.provisional_copied){fail(22);return;}
        /* Only native-captured, validated R slices reach this read-only backend.
         * Each poll acquires one independent physical page. No address, payload
         * or completion attestation comes from USB; no writer is called. */
        uint8_t *raw=phase==PROVISIONAL_FIRST?work.raw:work.provisional_again;
        if(ln_n58_volume_proposal_read(epoch,slice.ce,slice.row,raw)!=1u||!ln_n58_nand_dma_idle()){fail(23);return;}
        if(phase==PROVISIONAL_FIRST){phase=PROVISIONAL_SECOND;return;}
        if(!same(work.raw,work.provisional_again,work.root.state.physical_bytes)){fail(23);return;}
        int corrected=ln_n58_media_page_decode(work.raw,work.root.state.physical_bytes,
            work.root.state.parity[slice.ce],true,work.projection);
        const uint8_t *staging=(const uint8_t *)(uintptr_t)0x08800000u;
        if(corrected<0||!same(work.projection+slice.offset,staging+work.provisional_copied,slice.bytes)){fail(23);return;}
        ln_sha256_update(&work.provisional_hash,work.projection+slice.offset,slice.bytes);
        work.provisional_corrected+=(unsigned)corrected;work.provisional_copied+=slice.bytes;work.provisional_index++;
        phase=PROVISIONAL_FIRST;return;
    }
    if(phase==PROVISIONAL_FINISH){
        uint8_t digest[32],evidence[1024],ids[64];uint64_t first,sectors;
        ln_sha256_finish(&work.provisional_hash,digest);
        if(work.provisional_copied!=work.installation.recovery_bytes||!same(digest,work.installation.recovery_sha256,32)||
           !ln_n58_volume_evidence(epoch,evidence)||!same(evidence,work.evidence,1024)||
           !ln_n58_volume_boot_admit(epoch,ids)||!same(ids,work.ids,64)||!provisional_partition(&first,&sectors)||
           !ln_n58_recovery_pins_build(&work.provisional_pins,&work.provisional_file.capture.policy,
                &work.provisional_reference,work.provisional_map,work.provisional_reference.bytes)){fail(24);return;}
        uint8_t *out=work.provisional_report;const uint8_t magic[8]={'L','N','N','4','R','P','O','1'};
        for(unsigned n=0;n<8;n++)out[n]=magic[n];
        const uint32_t words[]={1,352,epoch,work.provisional_file.capture.mapping_epoch,work.provisional_reference.bytes,
            work.provisional_file.capture.count,work.provisional_copied,work.provisional_pins.protected_blocks,
            work.provisional_corrected,15,0};
        for(unsigned n=0;n<11;n++)ln_write_le32(out+8+4u*n,words[n]);
        struct ln_n58_initial_quarantine_target target;
        int candidate=ln_n58_initial_quarantine_candidate(&work.root,&target);
        if(candidate<0){fail(24);return;}
        ln_write_le32(out+52,candidate?target.ce:4u);ln_write_le32(out+56,candidate?target.physical_block:UINT32_MAX);
        ln_write_le32(out+60,candidate?(unsigned)ln_n58_recovery_pins_protected(&work.provisional_pins,
            target.ce,target.physical_block*128u):UINT32_MAX);
        struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,work.payload,4096);ln_sha256_finish(&hash,out+64);
        ln_sha256_init(&hash);ln_sha256_update(&hash,work.evidence,1024);ln_sha256_finish(&hash,out+96);
        for(unsigned n=0;n<32;n++){
            out[128+n]=work.provisional_reference.sha256[n];out[160+n]=digest[n];
            out[192+n]=work.provisional_nonce[n];out[256+n]=work.installation.id[n];
        }
        ln_sha256_init(&hash);ln_sha256_update(&hash,work.physical_sha256[0],128);ln_sha256_finish(&hash,out+224);
        ln_sha256_init(&hash);ln_sha256_update(&hash,work.provisional_pins.blocks[0],sizeof(work.provisional_pins.blocks));
        ln_sha256_finish(&hash,out+288);ln_write_le32(out+348,ln_crc32(out,348));
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
        if(resume_mask){fail(26);return;}
        work.initial_files.epoch=epoch;work.initial_files.mount_epoch=work.provisional_mount_epoch;
        for(unsigned n=0;n<32;n++){
            work.initial_files.proposal_sha256[n]=out[64+n];
            work.initial_files.mount_nonce[n]=work.provisional_file.capture.policy.mount_nonce[n];
            work.initial_files.initializer_build_id[n]=initial_plan_build[n];
        }
        phase=INITIAL_FILES_OPEN;
#else
        phase=READY;
#endif
    }
}
void ln_n58_root_prepare_poll(void){
    if(in_poll)return;in_poll=true;poll();
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
    commission_poll();
#endif
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    publish_poll();
#endif
    in_poll=false;
}
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
bool ln_n58_root_prepare_commission(void){
    /* Cached/idle admission only. The native constructor revalidates every
     * retained binding after the normal filesystem owner has been frozen. */
    if(!commission_abi_valid()||commission_requested||phase!=READY||error||!work_initialized||resume_mask||
       work.initial_plan.phase!=LN_N58_RELOCATION_COMPLETE||work.initial_plan.error||
       work.initial_plan.unsafe_latched||!initial_files_live())return false;
    commission_requested=true;return true;
}
static void commission_poll(void){
    if(!commission_requested||commission_error)return;
    /* Keep the same physical foreground exclusion used by preparation and
     * the normal read adapter. READY returns before poll's ordinary guards. */
    if(ln_display_busy())return;
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK)return;
    if(!commission_start_attempted){
        commission_start_attempted=true;
        uint64_t first,sectors;
        if(!commission_abi_valid()||phase!=READY||error||!initial_files_live()||!provisional_partition(&first,&sectors)){
            commission_error=1;return;
        }
        if(!ln_storage_initial_commission_freeze(&work.initial_plan,epoch,work.provisional_mount_epoch)){
            commission_error=2;return;
        }
        if(!ln_n58_volume_initial_commission_begin(&work.initial_plan,&work.initial_files,
            &work.initial_result,first,sectors)){commission_error=3;return;}
    }
    ln_n58_volume_initial_commission_poll();
}
void ln_n58_root_prepare_commission_status(uint32_t out[14]){
    ln_n58_volume_initial_commission_status(out);
    if(!out[0]&&commission_requested){
        out[0]=commission_error?LN_N58_COMMISSION_REFUSED:LN_N58_COMMISSION_PENDING;
        out[1]=commission_error;out[2]=epoch;
    }
}
bool ln_n58_root_prepare_commission_return_ready(void){
    if(!commission_requested)return ln_n58_volume_relocation_return_ready();
    if(!commission_start_attempted)return false;
    if(commission_error){
        uint32_t state[14];ln_n58_volume_initial_commission_status(state);
        if(state[0])return false; /* An entered native lifetime keeps its fence. */
        /* A constructor refusal before any native command can return from a
         * still-idle original mount or the retained read-only service freeze. */
        return ln_storage_initial_commission_frozen(&work.initial_plan,epoch,work.provisional_mount_epoch)||
            initial_files_live();
    }
    return ln_n58_volume_initial_commission_return_ready();
}
#endif
void ln_n58_root_prepare_status(uint32_t out[14]){
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    const unsigned format=3;
#else
    const unsigned format=resume_mask?1u:2u;
#endif
    uint32_t values[14]={phase,error,epoch,bank,page,reads,usb_bytes,epoch?work.root.state.media_first_page:0,
        epoch?work.root.state.media_pages:0,offset,phase==READY,format,epoch?work.root.state.physical_bytes:0,sizeof(work)};
    for(unsigned n=0;n<14;n++)out[n]=values[n];
}
bool ln_n58_root_prepare_read(unsigned selector,unsigned at,uint8_t *out,unsigned count){
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    if(selector==12u&&out&&count&&count<=64u&&at<=64u&&count<=64u-at){
        uint8_t report[64];const uint8_t magic[8]={'L','N','N','4','I','P','R','1'};
        for(unsigned n=0;n<8;n++)report[n]=magic[n];
        /* This reserved workspace is initialized only after storage mounts.
         * Before then it can still contain the preceding RAM image. Never
         * expose those bytes as file progress or controller status. */
        uint32_t words[14]={1,64,phase,error,epoch};
        if(work_initialized){
            const uint32_t progress[]={work.initial_file_index,work.initial_file_offset,work.file.size,
                work.initial_plan.phase,work.initial_plan.index,work.initial_plan.reads,
                work.initial_plan.error,work.initial_plan.last_status,work.initial_plan.unsafe_latched};
            for(unsigned n=0;n<9;n++)words[5+n]=progress[n];
        }
        for(unsigned n=0;n<14;n++)ln_write_le32(report+8+4u*n,words[n]);
        for(unsigned n=0;n<count;n++)out[n]=report[at+n];return true;
    }
#endif
    if(phase!=READY||epoch!=ln_n58_volume_source_epoch()||!out||!count||count>64u)return false;
    const uint8_t *data=0;unsigned bytes=0;
    if(selector==0){data=work.payload;bytes=4096;}
    else if(selector>=1&&selector<=3){
        if(frame_member!=selector-1u){
            if(!ln_n58_recovery_root_frame_encode(work.payload,selector-1u,work.frame,work.projection))return false;
            frame_member=selector-1u;
        }data=work.frame;bytes=1536;
    }else if(selector==4){data=work.evidence;bytes=1024;}
    else if(selector==5){data=(const uint8_t *)work.physical_sha256;bytes=128;}
    else if(selector==6){data=work.quarantine_observation;bytes=256;}
    else if(selector==7&&!resume_mask){data=work.provisional_report;bytes=352;}
    else if(selector==8&&!resume_mask){data=work.provisional_map;bytes=work.provisional_reference.bytes;}
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    else if(selector==9&&!resume_mask){data=work.initial_plan_frame;bytes=1536;}
    else if(selector==10&&!resume_mask){data=work.initial_successor_wire;bytes=4160;}
    else if(selector==11&&!resume_mask){data=work.initial_files_wire;bytes=512;}
#endif
    if(!data||at>bytes||count>bytes-at)return false;
    for(unsigned n=0;n<count;n++)out[n]=data[at+n];return true;
}
bool ln_n58_root_prepare_publish(void){
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    if(publication.started||phase!=READY||!epoch||epoch!=ln_n58_volume_source_epoch())return false;
    struct ln_sha256 h;uint8_t digest[32];ln_sha256_init(&h);ln_sha256_update(&h,work.payload,4096);ln_sha256_finish(&h,digest);
    publication.started=true;publication.epoch=epoch;publication.phase=1;
    for(unsigned n=0;n<32;n++)publication.digest[n]=digest[n];return true;
#else
    return false;
#endif
}
void ln_n58_root_prepare_publication_status(uint32_t out[14]){
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    uint32_t v[14]={publication.phase,publication.error,publication.epoch,publication.member,
        publication.status,publication.verified,ln_n58_volume_boot_unsafe(),1,resume_mask,0,0,0,0,0};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
#else
    for(unsigned n=0;n<14;n++)out[n]=0;
#endif
}
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
static void publish_fail(unsigned why){publication.error=why;publication.phase=5;}
static void publish_poll(void){
    if(!publication.phase||publication.phase>=4)return;
    if(publication.epoch!=epoch||epoch!=ln_n58_volume_source_epoch()||phase!=READY){publish_fail(1);return;}
    if(ln_display_busy()||ln_storage_busy())return;
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK)return;
    unsigned row=(work.root.state.apple_bytes+1535u)/1536u;
    if(publication.phase==1){
        /* Fresh native controller transfer and evidence, never host status.
         * The immutable mapper epoch cannot restart while this owner is armed. */
        uint8_t evidence[1024];
        if(!ln_n58_volume_evidence(epoch,evidence)||!same(evidence,work.evidence,1024)){publish_fail(2);return;}
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
        struct ln_n58_initial_quarantine_target target;
        int enrollment=ln_n58_initial_quarantine_candidate(&work.root,&target);
        uint64_t first,sectors;
        /* A new immutable remap-only image must prove the exclusion natively
         * before the first Root append. Read-only host classification is not
         * admission. A partial-Root resume without fresh full R pins refuses. */
        if(resume_mask||!work.provisional_file.capture.provisional||
           !work.provisional_file.capture.complete||work.provisional_file.capture.active||
           work.provisional_file.capture.error||!provisional_partition(&first,&sectors)||
           enrollment<0||
           !ln_n58_recovery_map_validate(&work.provisional_file.capture.policy,work.provisional_map,
                work.provisional_reference.bytes,work.provisional_reference.sha256)||
           (enrollment&&!ln_n58_volume_initial_quarantine_remap(epoch,&target,&work.provisional_pins))||
           !ln_n58_volume_evidence(epoch,evidence)||!same(evidence,work.evidence,1024)){publish_fail(2);return;}
#endif
        if(!ln_n58_volume_boot_transfer(epoch)||
           !ln_n58_volume_root_arm(epoch,&publication,row,publication.digest)){publish_fail(2);return;}
        publication.phase=2;return;
    }
    if(publication.phase==2){
        unsigned member=publication.member;
        if(member>=3u){publication.phase=3;return;}
        struct ln_sha256 h;uint8_t digest[32];ln_sha256_init(&h);ln_sha256_update(&h,work.payload,4096);ln_sha256_finish(&h,digest);
        if(!same(digest,publication.digest,32)||
           !ln_n58_recovery_root_frame_encode(work.payload,member,work.frame,work.projection)){publish_fail(3);return;}
        frame_member=member;
        if(!(resume_mask&(1u<<member))){
            publication.status=ln_n58_volume_root_program(epoch,&publication,member+1u,row,work.frame);
            if(publication.status!=1u){publish_fail(4);return;}
        }
        /* The backend has already required two exact full physical readbacks.
         * Independently check the decoded member before counting this copy. */
        if(!ln_n58_volume_boot_read(epoch,member+1u,row,work.raw)||
           ln_n58_boot_page_decode(work.raw,work.root.state.physical_bytes,false,work.logical)!=0||
           !same(work.logical,work.frame,1536)){publish_fail(5);return;}
        publication.verified|=1u<<member;publication.member++;return;
    }
    if(publication.phase==3){
        if(publication.verified!=7u||!ln_n58_volume_boot_idle(epoch,&publication)){publish_fail(6);return;}
        publication.phase=4;
    }
}
#endif
#endif
