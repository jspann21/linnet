/* N58 binding for the shared Link parser, dispatcher and verified loader.
 * Native storage builds add a separate Root-bound inactive-slot update. */
#include "link.h"
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
#include "bulk_stage.h"
#ifdef LINNET_VIDEO
#include "services/video/video.h"
#endif
#ifdef LINNET_PHOTOS
#include "services/photos/photos.h"
#endif
#endif
#include "os_usb.h"
#include "nand_read.h"
extern bool ln_n58_nand_dma_idle(void);
#include "boot/include/loader.h"
#include "boot/include/linnet_bytes.h"
#include "kernel/platform_link.h"
#include "kernel/storage_link.h"
#include "kernel/runtime.h"
#include "hal/api/platform.h"
#include "hal/api/core.h"
#include "services/storage/storage.h"
#include "hal/arm1176/state.h"
#include "linnet_build.h"
#include "linnet_target.h"
#include "targets/nano4g-n58s/bootstrap/native_boot_handoff.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "recovery.h"
#include "native_boot.h"
#endif
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
#include "recovery.h"
#endif
#ifdef LINNET_AUDIO
#include "kernel/audio_link.h"
#include "services/music/player.h"
#include "hal/api/audio.h"
#include "pcm_dma.h"
#endif

static struct ln_loader loader;
static ln_link_backend backend;
static ln_link_dispatcher dispatcher;
static ln_link_parser parser;
static uint8_t tx[8192] __attribute__((section(".dram.usb"),aligned(32)));
static uint32_t tx_read,tx_write,action_end,action_sequence;
static bool failed;
static bool identity_loaded;
static uint32_t execution_generation;
static uint8_t execution_sha[32];
static int (*begin_image)(void *,uint32_t);
static int (*write_image)(void *,uint32_t,const uint8_t *,uint32_t);
static int (*read_loader)(void *,uint16_t,uint8_t *,uint32_t *);
static int can_reboot(void *context,uint16_t command);
int ln_development_stage_busy(void){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    return dispatcher.staging||ln_n58_bulk_upload_live();
#else
    return dispatcher.staging;
#endif
}
/* One-shot informational handoff from the verified RAM loader. It grants no
 * durable Boot health or installation authority. Connection reset does not
 * reset the execution generation or reuse a prior upload's verification. */
uint32_t ln_recovery_generation(void){
    if(!identity_loaded){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
        /* The recovery image is not an OS attempt. No saved upload certificate
         * supplies its persistent generation or startup health. Root identity
         * is returned separately by the native recovery observer. */
        identity_loaded=true;execution_generation=0;
#elif defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE)
        struct ln_n58_native_boot_handoff handoff;
        identity_loaded=true;
        if(ln_n58_native_boot_snapshot(&handoff)){
            execution_generation=handoff.boot_generation;
            for(unsigned n=0;n<32;n++)execution_sha[n]=handoff.image_sha256[n];
        }
#else
        const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
        volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x300u);
        uint8_t bytes[128];for(unsigned n=0;n<128;n++)bytes[n]=saved[n];
        saved[0]=0;ln_arm1176_barrier();identity_loaded=true;
        uint8_t difference=0;for(unsigned n=0;n<32;n++)difference|=bytes[8+n]^build[n];
        if(!difference&&ln_read_le32(bytes)==0x314b4e4cu&&ln_read_le32(bytes+72)==1&&
                ln_crc32(bytes,124)==ln_read_le32(bytes+124)){
            execution_generation=ln_read_le32(bytes+4);
            for(unsigned n=0;n<32;n++)execution_sha[n]=bytes[40+n];
        }
#endif
    }
    return execution_generation;
}
static void progress(void *context){(void)context;ln_core_watchdog_feed();}
static int idle(void *context){
    (void)context;
#ifdef LINNET_AUDIO
    if(ln_player_busy())return 0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    /* Both exclusive owners retain the ordinary storage lock after their
     * verified completion. Let the acknowledged normal reboot reach its
     * existing quiesce/DMA-idle checks without reopening ordinary storage. */
    if(ln_n58_recovery_os_update_state()==2||ln_n58_recovery_os_relocation_state()==4u)return 1;
#endif
    return !ln_storage_busy();
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static bool native_upload_ready(void){
#ifdef LINNET_IMAGE_OS
    if(ln_n58_bulk_upload_live())return false;
#endif
    /* Native startup verifies R in STAGE before confirmation. An unconfirmed
     * OS must not accept a host upload over that still-owned workspace. */
    return !ln_storage_native_update_frozen()&&!ln_storage_native_relocation_frozen()&&ln_n58_recovery_os_confirmed()&&
        ln_n58_recovery_os_state(0)==1u;
}
#endif
static int stage_begin(void *context,uint32_t size){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(!ln_n58_recovery_link_stage_allowed())return 0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!native_upload_ready())return 0;
#if defined(LINNET_IMAGE_OS)
    if(ln_n58_bulk_upload_live())return 0;
#endif
#endif
    return idle(context)&&begin_image(context,size);
}
static int stage_write(void *context,uint32_t offset,const uint8_t *bytes,uint32_t size){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(!ln_n58_recovery_link_stage_allowed())return 0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!native_upload_ready())return 0;
#if defined(LINNET_IMAGE_OS)
    if(ln_n58_bulk_upload_live())return 0;
#endif
#endif
    return idle(context)&&write_image(context,offset,bytes,size);
}

#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static struct ln_n58_bulk_owner bulk_owner;
bool ln_n58_bulk_upload_live(void){return bulk_owner.capacity&&bulk_owner.phase!=LN_N58_BULK_IDLE;}
static bool bulk_configured(void){
    return bulk_owner.capacity||(ln_n58_bulk_init(&bulk_owner,(uint8_t *)(uintptr_t)LINNET_STAGE_ADDRESS,LINNET_STAGE_CAPACITY));
}
static bool bulk_context(uint8_t out[160]){
    if(dispatcher.staging||!ln_n58_nand_dma_idle()||ln_storage_native_update_frozen()||
       ln_storage_native_relocation_frozen()||ln_n58_recovery_os_update_state()||
       ln_n58_recovery_os_relocation_state()||!ln_n58_recovery_os_confirmed())return false;
#ifdef LINNET_AUDIO
    if(ln_player_busy()||!ln_platform_audio_idle()||!ln_n58_pcm_idle())return false;
#endif
#ifdef LINNET_VIDEO
    if(ln_video_active()||ln_video_pending())return false;
#endif
#ifdef LINNET_PHOTOS
    if(ln_photos_active()||ln_photos_pending())return false;
#endif
    /* Existing read-only observers revalidate the current Root, all3 pristine
     * mirrors, exact frozen publication lease and idle NAND/ATA ownership.
     * No inventory pass, NAND command, cached grant or host proof is supplied. */
    uint8_t lease[640],media[256];
    /* Health publication changes the live FAT adapter from 0 to 1. A cold
     * already-confirmed boot legitimately retains 0. Bind the actual adapter
     * throughout RAM ownership rather than requiring a new health mutation. */
    unsigned filesystem_generation=ln_n58_recovery_os_filesystem_generation();
    if(filesystem_generation>1u||!ln_n58_recovery_os_lease_observe(lease)||!ln_n58_recovery_os_media_observe(media)||
       (ln_read_le32(media+140)&0x1ffu)!=0xfdu||ln_read_le32(media+136)||
       !ln_bytes_equal(lease+16,media+16,96)||
       ln_read_le64(lease+112)!=ln_read_le64(media+112)||
       ln_read_le32(lease+120)!=ln_read_le32(media+124)||
       ln_read_le32(lease+124)!=ln_read_le32(media+128)||
       ln_read_le32(media+124)!=ln_recovery_generation())return false;
    for(unsigned n=0;n<96;n++)out[n]=lease[16+n];
    for(unsigned n=0;n<32;n++)out[96+n]=execution_sha[n];
    ln_write_le64(out+128,ln_read_le64(media+112));ln_write_le32(out+136,ln_read_le32(media+128));
    ln_write_le32(out+140,ln_read_le32(media+120));ln_write_le32(out+144,ln_read_le32(media+124));
    ln_write_le32(out+148,filesystem_generation);ln_write_le32(out+152,1);ln_write_le32(out+156,0);return true;
}
bool ln_n58_bulk_upload_begin(const uint8_t request[256]){
    uint8_t context[160];
    return bulk_configured()&&!loader.verified&&bulk_context(context)&&
        ln_n58_bulk_begin(&bulk_owner,request,context,true);
}
bool ln_n58_bulk_upload_chunk(const uint8_t packet[65536],uint32_t crc){
    uint8_t context[160];bool ready=bulk_context(context);
    return bulk_configured()&&ln_n58_bulk_append(&bulk_owner,packet,crc,context,ready);
}
bool ln_n58_bulk_upload_status(uint8_t out[256]){
    uint8_t context[160];
    return bulk_configured()&&bulk_context(context)&&ln_n58_bulk_status(&bulk_owner,context,true,out);
}
static bool bulk_verify(void *expected,const uint8_t *image,uint32_t bytes){
    uint8_t context[160];
    if(!idle(0)||!bulk_context(context)||!ln_bytes_equal(context,bulk_owner.context,160)||
       bulk_owner.phase!=LN_N58_BULK_CONSUMED||image!=loader.config.stage||
       bytes<192u||bytes>loader.config.capacity||dispatcher.staging)return false;
    /* Import only the extent certified by this one-shot RAM owner. The normal
     * loader repeats whole-image SHA, container, target and memory policy.
     * Generic upload state and RAM_BOOT authority are never enabled. */
    loader.verified=0;loader.size=loader.offset=bytes;
    return backend.verify&&backend.verify(backend.context,bytes,expected);
}
static int native_bulk_dispatch(const ln_link_frame *q,ln_link_frame *r,uint8_t *reply){
    if(q->command!=178u&&q->command!=179u)return 0;
    r->command=q->command;r->sequence=q->sequence;r->payload=reply;r->length=2;
    r->flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;reply[0]=1;reply[1]=0;
    if(q->flags||!q->sequence)return 1;
    if(q->command==178u){
        if(q->length||!ln_n58_bulk_upload_status(reply))return 1;
        r->length=256;r->flags=LINNET_LINK_ACK;return 1;
    }
    uint8_t context[160];
    if(q->length!=56u||!q->payload||ln_read_le32(q->payload)!=loader.config.generation||
       !bulk_configured()||!bulk_context(context)||!idle(0)||
       !ln_n58_bulk_consume(&bulk_owner,q->payload+8,ln_read_le32(q->payload+4),q->payload+24,
            context,true,bulk_verify,(void *)(q->payload+24),progress))return 1;
    for(unsigned n=0;n<56;n++)reply[n]=q->payload[n];r->length=56;r->flags=LINNET_LINK_ACK;return 1;
}
#endif

static int read_identity(void *context,uint16_t command,uint8_t *bytes,uint32_t *size){
    if(command>=1&&command<=3){
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
        loader.config.capabilities=(ln_n58_recovery_link_stage_allowed()?LINNET_LOADER_CAP_UPLOAD:0u)|
            (ln_n58_recovery_link_restart_ready()?LINNET_LOADER_CAP_REBOOT_OS:0u);
#endif
#ifndef LINNET_N58_RECOVERY_LINK_CANDIDATE
        if(can_reboot(0,32))loader.config.capabilities|=LINNET_LOADER_CAP_REBOOT_OS;
        else loader.config.capabilities&=~LINNET_LOADER_CAP_REBOOT_OS;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        /* Storage admission is asynchronous; advertise return only after its
         * actual retired boundary, rather than the earlier USB initialization. */
        if(can_reboot(0,33))loader.config.capabilities|=LINNET_LOADER_CAP_REBOOT_BOOT;
        else loader.config.capabilities&=~LINNET_LOADER_CAP_REBOOT_BOOT;
        if(can_reboot(0,32))loader.config.capabilities|=LINNET_LOADER_CAP_REBOOT_OS;
        else loader.config.capabilities&=~LINNET_LOADER_CAP_REBOOT_OS;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(native_upload_ready())loader.config.capabilities|=LINNET_LOADER_CAP_UPLOAD;
        else loader.config.capabilities&=~LINNET_LOADER_CAP_UPLOAD;
        if(can_reboot(0,34))loader.config.capabilities|=LINNET_LOADER_CAP_REBOOT_DISK;
        else loader.config.capabilities&=~LINNET_LOADER_CAP_REBOOT_DISK;
#endif
        uint32_t flags=loader.config.health_flags;
        if(ln_arm1176_runtime_ready())flags|=LINNET_BOOT_HEALTH_MEMORY;
#ifndef LINNET_N58_RECOVERY_LINK_CANDIDATE
        uint32_t state[32];
        if(ln_runtime_state(state,32)==32){
            if(state[2]&1u)flags|=LINNET_BOOT_HEALTH_SERVICES;
            if(state[13])flags|=LINNET_BOOT_HEALTH_FIRST_FRAME;
        }
        if(ln_storage_mounted()&&ln_storage_startup_complete())flags|=LINNET_BOOT_HEALTH_STORAGE_RESOLVED;
#endif
#ifdef LINNET_AUDIO
        struct ln_audio_status audio;ln_audio_snapshot(&audio);
        if(!audio.fault&&!audio.playing)flags|=LINNET_BOOT_HEALTH_AUDIO_IDLE;
#endif
        /* Link's runtime readiness is not a persistent Boot healthy ACK. */
        ln_loader_set_health(&loader,flags);
    }
    return read_loader(context,command,bytes,size);
}
static int can_reboot(void *context,uint16_t command){
    (void)context;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    return command==32u&&ln_n58_recovery_link_restart_ready();
#else
    if(command==32
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
       ||command==34
#endif
       ){
        if(!ln_storage_quiesce_ready())return 0;
#ifdef LINNET_AUDIO
        struct ln_audio_status audio;ln_audio_snapshot(&audio);
        if(ln_player_busy()||audio.playing||audio.fault||!ln_n58_pcm_idle())return 0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        unsigned update=ln_n58_recovery_os_update_state();
        return (command==32u&&ln_n58_recovery_os_relocation_state()==4u)||
            (!ln_storage_native_relocation_frozen()&&((command==32u&&update==2u)||
             (update==0u&&ln_n58_recovery_os_confirmed()&&ln_n58_recovery_os_state(0)==1u)));
#elif defined(LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE)
        return 0; /* These distinct maintenance owners need their own retirement. */
#else
        struct ln_n58_reader_status reader;ln_n58_reader_snapshot(&reader);
        return reader.phase==LN_N58_READER_READY&&!reader.error&&ln_n58_nand_dma_idle();
#endif
    }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_storage_quiesce_ready()||
       (ln_n58_recovery_os_state(0)!=1&&ln_n58_recovery_os_update_state()!=2))return 0;
#endif
    volatile uint32_t *saved=(volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x100u);
    return command==33&&saved[0]==0x31524e4cu&&saved[1]==0x22000050u&&
        saved[2]&&saved[2]<=0xffb0u&&ln_crc32((void *)(uintptr_t)saved[1],saved[2])==saved[3];
#endif
}
static int reboot(void *context,uint16_t command){
    if(!can_reboot(context,command))return 0;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(!ln_n58_recovery_link_quiesce())return 0;
    ln_platform_hardware_reset();
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(command==34){
#ifdef LINNET_AUDIO
        if(!ln_audio_stop()||!ln_n58_pcm_idle())return 0;
#endif
        ln_runtime_request_disk_mode();return 1;
    }
#endif
    if(command==32){
#ifdef LINNET_AUDIO
        if(!ln_audio_stop()||!ln_n58_pcm_idle())return 0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        if(!ln_storage_quiesce()||!ln_n58_recovery_os_quiesce())return 0;
#else
        /* This adapter cannot write/flush/standby NAND. Its admitted idle
         * reader needs no fabricated successful storage power operation. */
        struct ln_n58_reader_status reader;ln_n58_reader_snapshot(&reader);
        if(!ln_storage_quiesce_ready()||reader.phase!=LN_N58_READER_READY||
           reader.error||!ln_n58_nand_dma_idle())return 0;
#endif
        ln_platform_hardware_reset();
    }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(command==33u&&!dispatcher.staging)ln_n58_recovery_os_enter_paired();
#endif
    ln_n58_os_return();return 0;
}
static int enter(void *context,const uint8_t *payload,uint32_t size,uint32_t load,
        uint32_t entry,const uint8_t build[32],const uint8_t sha[32],uint32_t generation){
    (void)context;
    /* Native platform performs complete DMA/cache/vector shutdown and copies
     * from the disjoint staging reservation through its existing SRAM stub. */
    if(!can_reboot(context,33))return 0;
    uint8_t bytes[128]={0};ln_write_le32(bytes,0x314b4e4cu);ln_write_le32(bytes+4,generation);
    for(unsigned n=0;n<32;n++){bytes[8+n]=build[n];bytes[40+n]=sha[n];}
    ln_write_le32(bytes+72,1);ln_write_le32(bytes+124,ln_crc32(bytes,124));
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x300u);
    saved[0]=0;for(unsigned n=4;n<128;n++)saved[n]=bytes[n];
    ln_arm1176_barrier();for(unsigned n=0;n<4;n++)saved[n]=bytes[n];ln_arm1176_barrier();
    return ln_platform_enter(payload,size,load,entry);
}
void ln_n58_link_reset(void){
    tx_read=tx_write=action_end=action_sequence=0;failed=false;
    loader.verified=0;loader.size=loader.offset=0;
    ln_link_parser_init(&parser);ln_link_dispatch_init(&dispatcher,&backend);
}
void ln_n58_link_init(void){
    struct ln_loader_config config={0};
    const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    config.stage=(uint8_t *)(uintptr_t)LINNET_STAGE_ADDRESS;
    config.capacity=LINNET_STAGE_CAPACITY;
    config.policy.target=LINNET_TARGET_NUMBER;config.policy.allowed_profiles=LN_N58_NATIVE_OS_PROFILES;
    config.policy.ram_start=LINNET_LOAD_ADDRESS;config.policy.ram_size=LINNET_OS_CAPACITY;
    config.profile=0;config.image_kind=0;
#ifdef LINNET_PROFILE_DEV
    config.profile=1;
#endif
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    config.image_kind=1;
#endif
    config.generation=ln_recovery_generation();
    config.capabilities=0;
#ifndef LINNET_N58_RECOVERY_LINK_CANDIDATE
    config.capabilities=LINNET_LOADER_CAP_UPLOAD;
#ifndef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(config.generation!=UINT32_MAX)config.capabilities|=LINNET_LOADER_CAP_RAM_BOOT;
#endif
#endif
    if(can_reboot(0,33))config.capabilities|=LINNET_LOADER_CAP_REBOOT_BOOT;
    for(unsigned n=0;n<32;n++){config.build_id[n]=build[n];config.image_sha256[n]=execution_sha[n];}
    config.actions.progress=progress;config.actions.quiesce=idle;
    config.actions.chainload=enter;config.actions.can_reboot=can_reboot;config.actions.reboot=reboot;
    if(!ln_loader_init(&loader,&config,&backend)){failed=true;return;}
    begin_image=backend.begin;write_image=backend.write;read_loader=backend.read;
    backend.begin=stage_begin;backend.write=stage_write;backend.read=read_identity;ln_n58_link_reset();
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static int native_scratch_dispatch(const ln_link_frame *q,ln_link_frame *r,uint8_t *reply){
    if(q->command!=81u&&q->command!=82u)return 0;
    r->command=q->command;r->sequence=q->sequence;r->payload=reply;r->length=8;
    r->flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;
    uint32_t generation=ln_recovery_generation();
    ln_write_le32(reply,generation);ln_write_le32(reply+4,0);
    if(q->flags||!q->sequence||!q->payload||!native_upload_ready()||
       !idle(0)||dispatcher.staging||!ln_storage_prepared())return 1;
    if(q->command==81u){
        if(q->length!=8u)return 1;
        uint32_t offset=ln_read_le32(q->payload),n=ln_read_le32(q->payload+4);
        if(!n||n>1008u||!ln_storage_read(LN_STORAGE_SCRATCH,offset,reply+4,n))return 1;
        ln_write_le32(reply,offset);r->length=(uint16_t)(4u+n);
    }else{
        if(q->length<=8u||q->length>1016u||ln_read_le32(q->payload)!=generation)return 1;
        uint32_t offset=ln_read_le32(q->payload+4),n=q->length-8u;
        if(offset>UINT32_MAX-n||!ln_storage_write(LN_STORAGE_SCRATCH,offset,q->payload+8,n)||
           !ln_storage_flush())return 1;
        ln_write_le32(reply+4,offset+n);
    }
    r->flags=LINNET_LINK_ACK;return 1;
}
static int native_relocation_dispatch(const ln_link_frame *q,ln_link_frame *r,uint8_t *reply){
    if(q->command<174u||q->command>176u)return 0;
    r->command=q->command;r->sequence=q->sequence;r->payload=reply;r->length=0;
    r->flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;
    if(q->flags||!q->sequence)return 1;
#ifdef LINNET_IMAGE_OS
    if(q->command==175u&&ln_n58_bulk_upload_live())return 1;
#endif
    if(q->command==174u){
        if(q->length||!ln_n58_recovery_os_relocation_observe(reply))return 1;
        r->length=512;
    }else if(q->command==175u){
        if(q->length!=72u||!q->payload||dispatcher.staging||!idle(0)||
           !ln_storage_native_relocation_begin(q->payload))return 1;
        loader.verified=0;for(unsigned n=0;n<72u;n++)reply[n]=q->payload[n];r->length=72;
    }else{
        if(q->length!=64u||!q->payload||!ln_n58_recovery_os_relocation_continue(q->payload,q->payload+32))return 1;
        for(unsigned n=0;n<64u;n++)reply[n]=q->payload[n];r->length=64;
    }
    r->flags=LINNET_LINK_ACK;return 1;
}
static int native_update_dispatch(const ln_link_frame *q,ln_link_frame *r,uint8_t *reply){
    if(q->command!=161u&&q->command!=162u&&q->command!=177u)return 0;
    r->command=q->command;r->sequence=q->sequence;r->payload=reply;r->length=0;
    r->flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;
    if(q->flags||!q->sequence)return 1;
    if(q->command==177u){
        if(q->length||dispatcher.staging||!ln_n58_recovery_os_lease_observe(reply))return 1;
        r->length=640;r->flags=LINNET_LINK_ACK;return 1;
    }
    if(q->command==162u){
        if(q->length||!ln_n58_recovery_os_observe(reply+4))return 1;
        ln_write_le32(reply,ln_n58_recovery_os_update_state());r->length=420;r->flags=LINNET_LINK_ACK;return 1;
    }
    if(q->length!=72u||!q->payload||!loader.verified||
       ln_read_le32(q->payload)!=loader.config.generation||ln_read_le32(q->payload+4)!=loader.size||
       !ln_bytes_equal(q->payload+40,loader.candidate_sha256,32)||
       !ln_storage_native_update_begin(loader.config.stage,loader.size,q->payload+8))return 1;
    /* ACK means accepted, never installed/healthy. The owner retains STAGE
     * until reset; ordinary uploads and filesystem calls now refuse. */
    for(unsigned n=0;n<72;n++)reply[n]=q->payload[n];loader.verified=0;
    r->length=72;r->flags=LINNET_LINK_ACK;return 1;
}
#endif
bool ln_n58_link_receive(const uint8_t *bytes,uint32_t size){
    if(failed||!bytes||!size||size>64||action_sequence)return false;
    for(uint32_t n=0;n<size;n++){
        ln_link_frame request,response;
        int result=ln_link_parser_feed(&parser,bytes[n],&request);
        if(result<0){failed=true;return false;}
        if(result!=1)continue;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
        /* Recovery owns a separate one-shot repair job. OS controls, RAM
         * entry and generic storage cannot reach the uninitialized executive.
         * Upload callbacks remain disabled until fresh native claim/lease. */
        int handled=0;
        if(request.command==32u){
            if(can_reboot(0,32u))loader.config.capabilities|=LINNET_LOADER_CAP_REBOOT_OS;
            else loader.config.capabilities&=~LINNET_LOADER_CAP_REBOOT_OS;
        }
        if(request.command!=1u&&request.command!=2u&&request.command!=3u&&
           !(request.command>=16u&&request.command<=19u)&&request.command!=32u){
            handled=1;response.command=request.command;response.sequence=request.sequence;
            response.payload=dispatcher.reply;response.length=0;
            response.flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;
            if(request.command==163u&&!request.flags&&request.sequence&&!request.length&&
               ln_n58_recovery_link_observe(dispatcher.reply)){
                response.length=256;response.flags=LINNET_LINK_ACK;
            }else if(request.command==164u&&!request.flags&&request.sequence&&request.length==32u&&
                     ln_n58_recovery_link_claim(request.payload)){
                for(unsigned n=0;n<32;n++)dispatcher.reply[n]=request.payload[n];
                response.length=32;response.flags=LINNET_LINK_ACK;
            }else if(request.command==165u&&!request.flags&&request.sequence&&request.length==68u&&
                     loader.verified&&ln_read_le32(request.payload)==loader.size&&
                     ln_bytes_equal(request.payload+36,loader.candidate_sha256,32)&&
                     ln_n58_recovery_link_install(loader.config.stage,loader.size,request.payload+4,request.payload+36)){
                for(unsigned n=0;n<68;n++)dispatcher.reply[n]=request.payload[n];
                loader.verified=0;response.length=68;response.flags=LINNET_LINK_ACK;
            }else if(request.command==166u&&!request.flags&&request.sequence&&!request.length&&
                     ln_n58_recovery_link_job_observe(dispatcher.reply)){
                response.length=512;response.flags=LINNET_LINK_ACK;
            }else if(request.command==167u&&!request.flags&&request.sequence&&request.length==32u){
                const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
                if(ln_bytes_equal(request.payload,build,32)&&ln_n58_recovery_link_select()){
                    for(unsigned n=0;n<32;n++)dispatcher.reply[n]=build[n];
                    response.length=32;response.flags=LINNET_LINK_ACK;
                }
            }else if(request.command==169u&&!request.flags&&request.sequence&&request.length==160u&&
                     !dispatcher.staging&&!loader.verified&&
                     ln_n58_recovery_apple_storage_begin(request.payload)){
                for(unsigned n=0;n<160;n++)dispatcher.reply[n]=request.payload[n];
                response.length=160;response.flags=LINNET_LINK_ACK;
            }else if(request.command==170u&&!request.flags&&request.sequence&&!request.length&&
                     ln_n58_recovery_apple_storage_observe(dispatcher.reply)){
                response.length=512;response.flags=LINNET_LINK_ACK;
            }else if(request.command==170u&&!request.flags&&request.sequence&&request.length==160u&&
                      ln_n58_recovery_apple_storage_fault(request.payload,dispatcher.reply)){
                response.length=512;response.flags=LINNET_LINK_ACK;
            }else if(request.command==171u&&!request.flags&&request.sequence&&request.length==160u&&
                     !dispatcher.staging&&!loader.verified&&ln_n58_recovery_apple_restore_begin(request.payload)){
                for(unsigned n=0;n<160;n++)dispatcher.reply[n]=request.payload[n];
                response.length=160;response.flags=LINNET_LINK_ACK;
            }else if(request.command==172u&&!request.flags&&request.sequence&&!request.length&&
                     ln_n58_recovery_apple_restore_observe(dispatcher.reply)){
                response.length=512;response.flags=LINNET_LINK_ACK;
            }
        }
#else
        int handled=ln_platform_link_dispatch(&request,&response,dispatcher.reply);
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#if defined(LINNET_IMAGE_OS)
        if(!handled)handled=native_bulk_dispatch(&request,&response,dispatcher.reply);
#endif
        if(!handled)handled=native_relocation_dispatch(&request,&response,dispatcher.reply);
        if(!handled)handled=native_update_dispatch(&request,&response,dispatcher.reply);
        /* Bounded scratch diagnostics retain the generic generation and FAT
         * checks. Other generic storage mutations cannot bypass native Root. */
        if(!handled)handled=native_scratch_dispatch(&request,&response,dispatcher.reply);
#endif
#ifndef LINNET_N58_RECOVERY_LINK_CANDIDATE
        if(!handled)handled=ln_storage_link_readonly(&request,&response,dispatcher.reply);
#endif
#ifdef LINNET_AUDIO
        if(!handled)handled=ln_audio_link_dispatch(&request,&response,dispatcher.reply);
#endif
        if(!handled&&!ln_link_dispatch(&dispatcher,&request,&response)){failed=true;return false;}
        uint8_t encoded[LINNET_LINK_MAX_FRAME];
        uint32_t length=ln_link_encode(&response,encoded,sizeof encoded);
        if(!length||length>sizeof tx-(tx_write-tx_read)){failed=true;return false;}
        for(uint32_t j=0;j<length;j++)tx[(tx_write+j)%sizeof tx]=encoded[j];
        tx_write+=length;
        if(dispatcher.deferred){action_end=tx_write;action_sequence=response.sequence;}
    }
    return true;
}
uint32_t ln_n58_link_read(uint8_t *bytes,uint32_t capacity){
    if(failed||!bytes)return 0;
    uint32_t size=tx_write-tx_read;if(size>capacity)size=capacity;
    for(uint32_t n=0;n<size;n++)bytes[n]=tx[(tx_read+n)%sizeof tx];
    return size;
}
void ln_n58_link_retire(uint32_t size){
    if(size>tx_write-tx_read){failed=true;return;}
    tx_read+=size;
    if(action_sequence&&tx_read==action_end){
        uint32_t sequence=action_sequence;action_sequence=0;
        (void)ln_link_dispatch_ack_sent(&dispatcher,sequence);
        /* A failed transition cannot replay its already accepted action. */
        failed=true;
    }
}
