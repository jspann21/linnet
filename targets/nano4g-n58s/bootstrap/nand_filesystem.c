/* Native read-only media discovery. Uses Linnet's existing FAT32 reader;
 * neither its block adapter nor the volume mapper can program NAND. Outer
 * Apple partition units and nested BPB units are separately admitted. */
#include "boot/include/linnet_bytes.h"
#include "services/storage/fat32.h"
#ifdef LINNET_N58_NATIVE_IMAGE_READER
#include "boot/include/linnet_boot.h"
#define IMAGE_STAGE 0x08800000u
#define IMAGE_CAPACITY 0x00400000u
enum {IMAGE_IDLE,IMAGE_OPEN,IMAGE_READ,IMAGE_WAIT,IMAGE_VALIDATE,IMAGE_READY,IMAGE_FAILED};
static unsigned image_phase,image_slot,image_bytes,image_offset,image_chunk,image_validation;
static bool image_header_seen;
static int image_error;
static struct ln_image_info image_info;
static struct ln_fat32_file image_file;
static void image_poll(void);
static bool image_busy(void){return image_phase>=IMAGE_OPEN&&image_phase<=IMAGE_VALIDATE;}
#ifdef LINNET_N58_DEVELOPMENT_BOOT
extern bool ln_n58_development_header(const uint8_t *);
extern bool ln_n58_development_validate(const uint8_t *,uint32_t,struct ln_image_info *);
extern _Noreturn void ln_n58_development_boot(void);
extern _Noreturn void ln_n58_development_fallback(void);
#endif
#endif

extern uint32_t ln_n58_volume_pages(void);
extern uint32_t ln_n58_volume_read512(uint32_t,uint8_t out[512]);
enum {OFF,OUTER,MEDIA,CANDIDATES,BACKUP,FSINFO,MOUNT,ROOT,OPEN,READY,FAILED};
static struct {
    struct ln_fat32 fat;
    struct ln_fat32_directory directory;
    uint8_t sector[512] __attribute__((aligned(32)));
    uint8_t boot[512];
} fs __attribute__((section(".dram.filesystem"),aligned(32)));
static unsigned phase,options,candidate,root_entries,root_clusters,root_sectors,last_cluster;
static unsigned sector_bytes,backup,info,reserved;
static int error;
static uint32_t media_start,media_sectors,nested_start,nested_sectors;
static uint32_t volume_start,volume_sectors;
static uint32_t mounted_mapper_epoch;
extern uint32_t ln_n58_volume_source_epoch(void);
static bool list_pending,linnet_present;
static void fail(int reason){error=reason;phase=FAILED;}
static int read_sector(uint32_t sector){return (int)ln_n58_volume_read512(sector,fs.sector);}
static bool signature(void){return fs.sector[510]==0x55&&fs.sector[511]==0xaa;}
static bool fat_type(unsigned type){return type==0xb||type==0xc;}
/* A unique FAT partition and non-overlapping, bounded populated entries.
 * A valid superfloppy BPB is admitted separately before examining its unused
 * MBR bytes. The containing volume bounds still apply to that candidate. */
static bool partition(uint32_t limit,uint32_t *start,uint32_t *sectors){
    if(!signature())return false;
    unsigned found=0;
    for(unsigned n=0;n<4;n++){
        const uint8_t *p=fs.sector+446+16*n;
        uint32_t first=ln_read_le32(p+8),size=ln_read_le32(p+12);
        if(!p[4]&&!first&&!size)continue;
        if(!p[4]||!first||!size||(p[0]&&p[0]!=0x80)||first>=limit||size>limit-first)return false;
        for(unsigned m=0;m<n;m++){
            const uint8_t *q=fs.sector+446+16*m;
            uint32_t other=ln_read_le32(q+8),length=ln_read_le32(q+12);
            if(length&&first<other+length&&other<first+size)return false;
        }
        if(fat_type(p[4])){*start=first;*sectors=size;found++;}
    }
    return found==1;
}
static bool bpb(uint32_t available,unsigned expected){
    const uint8_t *p=fs.sector;
    unsigned bytes=ln_read_le16(p+11),spc=p[13],res=ln_read_le16(p+14),fats=p[16];
    uint32_t total=ln_read_le32(p+32),fat=ln_read_le32(p+36),root=ln_read_le32(p+44);
    unsigned flags=ln_read_le16(p+40);
    if(!signature()||bytes<512||bytes>4096||(bytes&(bytes-1))||(expected&&bytes!=expected)||
       !spc||spc>128||(spc&(spc-1))||!res||(fats!=1&&fats!=2)||!total||!fat||
       ln_read_le16(p+17)||ln_read_le16(p+19)||ln_read_le16(p+22)||ln_read_le16(p+42)||
       (flags&0xff70u)||((flags&0x80u)&&(flags&15u)>=fats)||
       (uint64_t)total*(bytes>>9)>available)return false;
    uint64_t metadata=res+(uint64_t)fats*fat;
    if(metadata>=total)return false;
    unsigned shift=0;while((1u<<shift)!=spc)shift++;
    uint32_t clusters=(total-(uint32_t)metadata)>>shift;
    if(clusters<65525||clusters>0x0fffffed||root<2||root>=clusters+2||
       (uint64_t)fat*bytes<(uint64_t)(clusters+2)*4)return false;
    unsigned saved_info=ln_read_le16(p+48),saved_backup=ln_read_le16(p+50);
    return (saved_info==0xffff||saved_info<res)&&(saved_backup==0xffff||saved_backup<res);
}
static void select_candidate(uint32_t start,uint32_t sectors){
    options++;volume_start=start;volume_sectors=sectors;
    sector_bytes=ln_read_le16(fs.sector+11);reserved=ln_read_le16(fs.sector+14);
    info=ln_read_le16(fs.sector+48);backup=ln_read_le16(fs.sector+50);
    for(unsigned n=0;n<512;n++)fs.boot[n]=fs.sector[n];
}
static int block_io(void *context,enum ln_fat32_io operation,uint64_t lba,uint8_t *out,uint32_t generation){
    (void)context;
    if(operation!=LN_FAT32_READ||generation!=1||lba>=((uint64_t)ln_n58_volume_pages()<<3))return -1;
    return ln_n58_volume_read512((uint32_t)lba,out)==1?1:-1;
}
bool ln_n58_filesystem_busy(void){
#ifdef LINNET_N58_NATIVE_IMAGE_READER
    if(image_busy())return true;
#endif
    return phase>OFF&&phase<READY;
}
void ln_n58_filesystem_abort(void){
#ifdef LINNET_N58_NATIVE_IMAGE_READER
    if(phase>=MOUNT)ln_fat32_abandon(&fs.fat);
    image_phase=IMAGE_IDLE;image_error=0;image_bytes=image_offset=0;
    image_info=(struct ln_image_info){0};
#endif
    phase=OFF;error=0;
}
void ln_n58_filesystem_poll(void){
#ifdef LINNET_N58_NATIVE_IMAGE_READER
    if(phase==READY){image_poll();return;}
#endif
    uint32_t pages=ln_n58_volume_pages();
    if(!pages)return;
    if(phase==OFF){
        uint8_t *p=(uint8_t *)&fs;for(unsigned n=0;n<sizeof(fs);n++)p[n]=0;
        options=candidate=root_entries=root_clusters=root_sectors=last_cluster=0;
        volume_start=volume_sectors=media_start=media_sectors=nested_start=nested_sectors=0;
        sector_bytes=backup=info=reserved=0;list_pending=linnet_present=false;error=0;
        mounted_mapper_epoch=ln_n58_volume_source_epoch();phase=OUTER;
    }
    if(phase==OUTER){
        if(read_sector(0)!=1||!partition(pages,&media_start,&media_sectors)){fail(-100);return;}
        media_start<<=3;media_sectors<<=3;phase=MEDIA;return;
    }
    if(phase==MEDIA){
        if(read_sector(media_start)!=1){fail(-101);return;}
        if(bpb(media_sectors,0)){
            select_candidate(media_start,media_sectors);phase=BACKUP;return;
        }
        if(!partition(media_sectors,&nested_start,&nested_sectors)){
            nested_start=nested_sectors=0;
            if(!options){fail(-102);return;}
        }
        phase=CANDIDATES;return;
    }
    if(phase==CANDIDATES){
        if(nested_start&&candidate<4){
            unsigned shift=candidate++,scale=1u<<shift;
            if(nested_start>(UINT32_MAX>>shift)||nested_sectors>(UINT32_MAX>>shift))return;
            uint32_t offset=nested_start<<shift,size=nested_sectors<<shift;
            if(offset>=media_sectors||size>media_sectors-offset)return;
            int result=read_sector(media_start+(uint32_t)offset);
            if(result==65)return; /* No mapped page at this speculative unit. */
            if(result!=1){fail(-103);return;}
            if(bpb((uint32_t)size,scale*512))select_candidate(media_start+(uint32_t)offset,(uint32_t)size);
            return;
        }
        if(options!=1){fail(-104);return;}phase=BACKUP;return;
    }
    if(phase==BACKUP){
        if(backup&&backup<reserved){
            if(read_sector(volume_start+backup*(sector_bytes>>9))!=1||!signature()||
               !ln_bytes_equal(fs.sector+11,fs.boot+11,41)){fail(-105);return;}
        }
        phase=FSINFO;return;
    }
    if(phase==FSINFO){
        if(info&&info<reserved){
            if(read_sector(volume_start+info*(sector_bytes>>9))!=1||
               ln_read_le32(fs.sector)!=0x41615252||ln_read_le32(fs.sector+484)!=0x61417272||
               ln_read_le32(fs.sector+508)!=0xaa550000){fail(-106);return;}
        }
        struct ln_fat32_config config={.io=block_io,.disk_sectors=(uint64_t)pages<<3,.writable=false};
        ln_fat32_init(&fs.fat,&config);
        if(!ln_fat32_mount(&fs.fat,volume_start,volume_sectors,1)){fail(-107);return;}
        phase=MOUNT;return;
    }
    if(phase==MOUNT){
        int result=ln_fat32_poll(&fs.fat);if(!result)return;
        if(result!=1){fail(result);return;}phase=ROOT;return;
    }
    if(phase==ROOT){
        if(!list_pending){
            if(!ln_fat32_list(&fs.fat,&fs.directory,fs.sector,1)){fail(-109);return;}
            list_pending=true;
        }
        int result=ln_fat32_poll(&fs.fat);if(!result)return;
        if(result!=1){fail(result);return;}list_pending=false;
        bool end=fs.directory.end||!fs.fat.transferred;
        if(!end){
            /* Permit the terminal FAT lookup after exactly 32 full clusters;
             * refuse only if it produces a sector beyond that bound. */
            if(root_sectors>=32u*fs.fat.sectors_per_cluster){fail(-108);return;}
            root_sectors++;
            if(last_cluster!=fs.directory.cluster){last_cluster=fs.directory.cluster;root_clusters++;}
            for(unsigned n=0;n<512;n+=32){
                const uint8_t *p=fs.sector+n;
                if(!p[0]){end=true;break;}
                if(p[0]!=0xe5&&p[11]!=0x0f)root_entries++;
            }
        }
        if(!end)return;
        if(!ln_fat32_open_readonly(&fs.fat,0,"/.LINNET",1)){fail(-110);return;}
        phase=OPEN;return;
    }
    if(phase==OPEN){
        int result=ln_fat32_poll(&fs.fat);if(!result)return;
        if(result==1){
            if(!(fs.fat.file.attributes&16u)){fail(-111);return;}
            linnet_present=true;
        }else if(result!=LN_FAT32_NOT_FOUND){fail(result);return;}
        phase=READY;
    }
}
void ln_n58_filesystem_status(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','F','A','T','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    ln_write_le32(out+8,phase);ln_write_le32(out+12,(uint32_t)error);
    ln_write_le64(out+16,(uint64_t)volume_start<<9);ln_write_le64(out+24,(uint64_t)volume_sectors<<9);
    ln_write_le32(out+32,root_entries);ln_write_le32(out+36,root_clusters);
    ln_write_le32(out+40,phase>=MOUNT?fs.fat.clusters:0);ln_write_le32(out+44,sector_bytes);
    ln_write_le32(out+48,linnet_present);ln_write_le32(out+52,phase>=MOUNT?fs.fat.mounted:0);
    ln_write_le32(out+56,root_sectors);
}
/* Root records the outer Apple media view in native4096-byte pages. A nested
 * BPB may use a smaller sector size and an inner offset; preserve that
 * distinction while independently matching the freshly discovered outer view.
 * No diagnostic/host-provided size substitutes for this live mounted reader. */
bool ln_n58_filesystem_media_matches(uint32_t first_page,uint32_t pages){
    return phase==READY&&fs.fat.mounted&&pages&&
        (uint64_t)first_page*8u==media_start&&(uint64_t)pages*8u==media_sectors&&
        volume_start>=media_start&&volume_start-media_start<media_sectors&&volume_sectors&&
        volume_sectors<=media_sectors-(volume_start-media_start);
}
/* Native recovery preparation consumes the actual nested partition in
 * INTERNAL512 units. No Windows block size or saved host extent is accepted. */
bool ln_n58_filesystem_partition(uint32_t mapper_epoch,uint64_t *first,uint64_t *sectors){
    if(!first||!sectors||first==sectors||!mapper_epoch||mapper_epoch!=mounted_mapper_epoch||
       mapper_epoch!=ln_n58_volume_source_epoch()||phase!=READY||!fs.fat.mounted||
       !volume_sectors||volume_start<media_start||volume_start-media_start>=media_sectors||
       volume_sectors>media_sectors-(volume_start-media_start))return false;
    *first=volume_start;*sectors=volume_sectors;return true;
}

#ifdef LINNET_N58_GUARDED_RECOVERY_RUNTIME
extern bool ln_n58_nand_dma_idle(void);
static bool startup_read_done(void){
    for(unsigned n=0;n<0x00100000u;n++){
        int result=ln_fat32_poll(&fs.fat);
        if(!ln_n58_nand_dma_idle())return false;
        if(result)return result==LN_FAT32_DONE;
    }
    return false;
}
bool ln_n58_filesystem_startup_read(const char *path,uint8_t *bytes,unsigned count,unsigned *size){
    struct ln_fat32_file file;
    if(!count||count>0x00400000u||phase!=READY||image_busy()||mounted_mapper_epoch!=ln_n58_volume_source_epoch()||
       !ln_fat32_open_readonly(&fs.fat,0,path,1)||!startup_read_done())return false;
    file=fs.fat.file;
    if((file.attributes&0x18u)||count>file.size)return false;
    *size=file.size;
    return ln_fat32_read(&fs.fat,&file,0,bytes,count,1)&&startup_read_done()&&
        fs.fat.transferred==count;
}
#endif

#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_STANDALONE_CANDIDATE) && \
    defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)
#include "hal/api/platform.h"
extern bool ln_n58_nand_dma_idle(void);
/* A missing or wrongly shaped preference may use the normal default. A
 * failed read must retain CLOSED ownership instead of silently opening it. */
static int startup_settings_poll(uint32_t epoch,uint32_t started){
    for(unsigned n=0;n<0x00100000u;n++){
        if(epoch!=mounted_mapper_epoch||epoch!=ln_n58_volume_source_epoch())return LN_FAT32_STALE;
        if(!ln_n58_nand_dma_idle()||ln_time_us()-started>=2000000u)return LN_FAT32_IO;
        int result=ln_fat32_poll(&fs.fat);
        if(epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle()||
           ln_time_us()-started>=2000000u)return LN_FAT32_IO;
        if(result)return result;
    }
    return LN_FAT32_IO;
}
int ln_n58_filesystem_startup_settings(uint32_t epoch,uint8_t settings[512]){
    if(!settings||!epoch||phase!=READY||!fs.fat.mounted||image_busy()||
       epoch!=mounted_mapper_epoch||epoch!=ln_n58_volume_source_epoch()||!ln_n58_nand_dma_idle())return LN_FAT32_STALE;
    uint32_t started=ln_time_us();
    if(!ln_fat32_open_readonly(&fs.fat,0,"/.LINNET/STARTUP.CFG",1))return LN_FAT32_IO;
    int result=startup_settings_poll(epoch,started);
    if(result==LN_FAT32_NOT_FOUND)return 0;
    if(result!=LN_FAT32_DONE)return result;
    struct ln_fat32_file file=fs.fat.file;
    if(file.size!=512u||(file.attributes&0x18u))return 0;
    if(!ln_fat32_read(&fs.fat,&file,0,settings,512u,1))return LN_FAT32_IO;
    result=startup_settings_poll(epoch,started);
    if(result!=LN_FAT32_DONE)return result;
    return fs.fat.transferred==512u?1:LN_FAT32_IO;
}
#endif

#ifdef LINNET_N58_NATIVE_IMAGE_READER
/* Prepare real Linnet images from the shared persistent file names. This
 * read-only component never jumps: durable boot-attempt publication and the
 * native quiesce/handoff contract must be implemented before entry is allowed.
 * The complete image lives outside resident code, ECC, mapper and FAT state. */
bool ln_n58_filesystem_image_request(unsigned action){
#ifdef LINNET_N58_DEVELOPMENT_BOOT
    static const char *const paths[]={"/.LINNET/N58DEV.BIN","/.LINNET/N58DEV.BIN"};
#elif defined(LINNET_N58_GUARDED_RECOVERY_RUNTIME) || defined(LINNET_N58_RECOVERY_CANDIDATE)
    static const char *const paths[]={"/.LINNET/RECOVERY.LOS","/.LINNET/RECOVERY.LOS"};
#else
    static const char *const paths[]={"/.LINNET/OS0.LOS","/.LINNET/OS1.LOS"};
#endif
    if(action==3){ln_n58_filesystem_abort();return true;}
    if(!action||action>2||phase!=READY||image_busy())return false;
    image_slot=action-1;image_bytes=image_offset=image_chunk=image_validation=0;image_header_seen=false;
    image_error=0;image_info=(struct ln_image_info){0};
    image_phase=IMAGE_FAILED;
    if(!ln_fat32_open_readonly(&fs.fat,0,paths[image_slot],1)){
        image_error=LN_FAT32_IO;return false;
    }
    image_phase=IMAGE_OPEN;return true;
}
static void image_fail(int reason){image_error=reason;image_phase=IMAGE_FAILED;}
static void image_poll(void){
    uint8_t *const stage=(uint8_t *)(uintptr_t)IMAGE_STAGE;
    if(image_phase==IMAGE_OPEN){
        int result=ln_fat32_poll(&fs.fat);if(!result)return;
        if(result!=1){image_fail(result);return;}
        image_file=fs.fat.file;
        if((image_file.attributes&16u)||image_file.size<LINNET_IMAGE_HEADER_SIZE+4u||
           image_file.size>IMAGE_CAPACITY){image_fail(LN_FAT32_BOUNDS);return;}
        /* OS slots are preallocated. The header declares the image extent;
         * unused capacity is not part of the LNOS checksum. This preparation
         * does not replace BOOT0/1 publication length/digest verification. */
        image_bytes=LINNET_IMAGE_HEADER_SIZE;
        image_phase=IMAGE_READ;return;
    }
    if(image_phase==IMAGE_READ){
        if(image_offset==image_bytes){image_phase=IMAGE_VALIDATE;return;}
        image_chunk=image_bytes-image_offset;if(image_chunk>4096)image_chunk=4096;
        if(!ln_fat32_read(&fs.fat,&image_file,image_offset,stage+image_offset,image_chunk,1)){
            image_fail(LN_FAT32_IO);return;
        }
        image_phase=IMAGE_WAIT;return;
    }
    if(image_phase==IMAGE_WAIT){
        int result=ln_fat32_poll(&fs.fat);if(!result)return;
        if(result!=1||fs.fat.transferred!=image_chunk){image_fail(result<0?result:LN_FAT32_IO);return;}
        image_offset+=image_chunk;
        if(!image_header_seen){
#ifdef LINNET_N58_DEVELOPMENT_BOOT
            if(!ln_n58_development_header(stage)){image_fail(-100-LINNET_IMAGE_FORMAT);return;}
            uint32_t payload=ln_read_le32(stage+24);
#else
            if(ln_read_le32(stage)!=0x534f4e4cu||ln_read_le16(stage+4)!=0||
               ln_read_le16(stage+6)!=LINNET_IMAGE_HEADER_SIZE||
               ln_crc32(stage,124)!=ln_read_le32(stage+124)){
                image_fail(-100-LINNET_IMAGE_FORMAT);return;
            }
            uint32_t payload=ln_read_le32(stage+20);
#endif
            if(payload<4||payload>IMAGE_CAPACITY-LINNET_IMAGE_HEADER_SIZE||
               payload>image_file.size-LINNET_IMAGE_HEADER_SIZE){image_fail(LN_FAT32_BOUNDS);return;}
            image_bytes=LINNET_IMAGE_HEADER_SIZE+payload;image_header_seen=true;
#ifdef LINNET_N58_DEVELOPMENT_BOOT
            if(image_bytes!=image_file.size){image_fail(LN_FAT32_BOUNDS);return;}
#endif
        }
        image_phase=IMAGE_READ;return;
    }
    if(image_phase==IMAGE_VALIDATE){
#ifdef LINNET_N58_DEVELOPMENT_BOOT
        image_validation=ln_n58_development_validate(stage,image_bytes,&image_info)?
            LINNET_IMAGE_OK:LINNET_IMAGE_CHECKSUM;
#else
        const struct ln_image_policy policy={.target=1285,.allowed_profiles=7,
            .ram_start=0x08000000u,.ram_size=0x00400000u};
        image_validation=ln_image_validate(stage,image_bytes,&policy,&image_info);
#endif
        if(image_validation!=LINNET_IMAGE_OK){image_fail(-100-(int)image_validation);return;}
        image_phase=IMAGE_READY;
    }
}
#ifdef LINNET_N58_DEVELOPMENT_BOOT
void ln_n58_filesystem_development_step(void){
    if(phase==FAILED||image_phase==IMAGE_FAILED)ln_n58_development_fallback();
    if(phase!=READY)return;
    if(image_phase==IMAGE_IDLE)(void)ln_n58_filesystem_image_request(1);
    else if(image_phase==IMAGE_READY)ln_n58_development_boot();
}
#endif
void ln_n58_filesystem_image_status(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','L','O','S','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    ln_write_le32(out+8,image_phase);ln_write_le32(out+12,(uint32_t)image_error);
    ln_write_le32(out+16,image_slot);ln_write_le32(out+20,image_bytes);
    ln_write_le32(out+24,image_offset);ln_write_le32(out+28,image_validation);
    for(unsigned n=0;n<32;n++)out[32+n]=image_info.build_id[n];
}
#endif
