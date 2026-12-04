#include "native_wal_files.h"
#include "boot/include/linnet_bytes.h"
static const char *const paths[LN_N58_SYSTEM_FILES]={
    "/.LINNET/OS0.LOS","/.LINNET/OS1.LOS","/.LINNET/RECOVERY.LOS",
    "/.LINNET/STATE0.BIN","/.LINNET/STATE1.BIN","/.LINNET/SCRATCH.BIN","/.LINNET/WORK.BIN",
    "/.LINNET/MUSIC0.BIN","/.LINNET/MUSIC1.BIN","/.LINNET/UPDATE0.BIN","/.LINNET/UPDATE1.BIN",
    "/.LINNET/THEME0.BIN","/.LINNET/THEME1.BIN","/.LINNET/LISTS0.BIN","/.LINNET/LISTS1.BIN",
    "/.LINNET/GMSAVE0.BIN","/.LINNET/GMSAVE1.BIN"};
_Static_assert(LN_N58_SYSTEM_FILES<=LN_FAT32_SET_MAX,"Native file proof exceeds FAT set");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool same_file(const struct ln_fat32_file *a,const struct ln_fat32_file *b){
    return a->cluster==b->cluster&&a->size==b->size&&a->epoch==b->epoch&&
        a->directory_sector==b->directory_sector&&a->directory_offset==b->directory_offset&&a->attributes==b->attributes;
}
static void fail(struct ln_n58_wal_files *s,int error){
    if(!s->error)s->error=error;s->complete=false;s->phase=LN_N58_FILES_DRAIN;
}
static bool generation(struct ln_n58_wal_files *s){
    if(s->generation==UINT32_MAX){fail(s,LN_FAT32_STALE);return false;}
    s->generation++;return true;
}
static bool current(struct ln_n58_wal_files *s){
    return s->adapter->bound&&!s->adapter->poisoned&&
        s->adapter->backend.state(s->adapter->backend.context)<2u&&
        ln_bytes_equal(s->root_sha256,s->adapter->root_sha256,32)&&
        s->config.disk_sectors==s->adapter->disk_sectors&&s->config.context==s->adapter;
}
bool ln_n58_wal_partition_range(const uint8_t *mbr,unsigned scale,uint64_t sectors,
    uint64_t *first,uint64_t *count){
    if(!mbr||!first||!count||mbr[510]!=0x55||mbr[511]!=0xaa||
       !scale||scale>8u||(scale&(scale-1u)))return false;
    unsigned matches=0;
    uint64_t start_sector=0,sector_count=0;
    for(unsigned n=0;n<4;n++){
        const uint8_t *p=mbr+446+16u*n;
        uint32_t start=ln_read_le32(p+8),size=ln_read_le32(p+12);
        if(!p[0]&&!p[4]&&!start&&!size)continue;
        if((p[0]&&p[0]!=0x80)||!p[4]||!start||!size||
           ((uint64_t)start+size)*scale>sectors)return false;
        for(unsigned j=0;j<n;j++){
            const uint8_t *q=mbr+446+16u*j;
            uint32_t other=ln_read_le32(q+8),length=ln_read_le32(q+12);
            if(length&&(uint64_t)start<(uint64_t)other+length&&(uint64_t)other<(uint64_t)start+size)return false;
        }
        if(p[4]==0x0b||p[4]==0x0c){
            start_sector=(uint64_t)start*scale;sector_count=(uint64_t)size*scale;matches++;
        }
    }
    if(matches!=1u)return false;
    *first=start_sector;*count=sector_count;
    return true;
}
bool ln_n58_wal_files_begin(struct ln_n58_wal_files *s,struct ln_n58_wal_fat *a,
    const struct ln_fat32_config *config,uint32_t now,uint32_t timeout){
    if(!span(s,sizeof(*s))||((uintptr_t)s&31u)||s->started||!span(a,sizeof(*a))||
       !a->bound||a->poisoned||a->pending||a->issued||!span(config,sizeof(*config))||
       !config->io||!config->sectors_io||config->context!=a||config->disk_sectors!=a->disk_sectors||
       config->writable!=a->writable||!timeout||timeout>0x7fffffffu||
       !separate(s,sizeof(*s),a,sizeof(*a))||
       !ln_n58_wal_io_buffer_available(a->io,s,sizeof(*s)))return false;
    struct ln_fat32_config retained=*config;
    *s=(struct ln_n58_wal_files){.adapter=a,.config=retained,.phase=LN_N58_FILES_MOUNT,
        .generation=1,.deadline=now+timeout,.selected=UINT32_MAX,.started=true,.active=true};
    for(unsigned n=0;n<32u;n++)s->root_sha256[n]=a->root_sha256[n];
    ln_fat32_init(&s->fat,&s->config);return true;
}
void ln_n58_wal_files_cancel(struct ln_n58_wal_files *s){if(s&&s->active)s->canceled=true;}
static bool file_set(struct ln_n58_wal_files *s){
    const struct ln_n58_recovery_root *r=&s->adapter->io->root;
    if((s->found&7u)!=7u||s->fat.mounted!=1u)return false;
    for(unsigned n=0;n<3;n++)if(s->file[n].attributes&0x18u)return false;
    for(unsigned n=0;n<2;n++)if(s->file[n].size<132u||s->file[n].size>0x00400000u||
        s->file[n].size<r->state.slot_bytes[n]||(s->config.writable&&(s->file[n].attributes&1u)))return false;
    if(s->file[2].size!=r->recovery_bytes)return false;
    for(unsigned n=3;n<5;n++)if((s->found&(1u<<n))&&s->file[n].size!=512u)return false;
    return true;
}
void ln_n58_wal_files_poll(struct ln_n58_wal_files *s,uint32_t now){
    if(!s||!s->active)return;
    if(s->phase==LN_N58_FILES_DRAIN){
        if(!ln_n58_wal_fat_drain(s->adapter))return;
        ln_fat32_abandon(&s->fat);s->active=s->pending=false;s->phase=LN_N58_FILES_FAILED;return;
    }
    if(s->canceled||(int32_t)(now-s->deadline)>=0){fail(s,LN_FAT32_STALE);return;}
    if(!current(s)){fail(s,LN_FAT32_IO);return;}
    if(s->pending){
        int result=ln_fat32_poll(&s->fat);if(!result)return;s->pending=false;
        if(s->phase==LN_N58_FILES_MOUNT){
            if(result==LN_FAT32_FORMAT&&s->scale<8u){
                if(!s->scale)for(unsigned n=0;n<512u;n++)s->mbr[n]=s->fat.sector[n];
                s->scale=s->scale?s->scale*2u:1u;return;
            }
            if(result!=LN_FAT32_DONE||s->fat.mounted!=1u){fail(s,result<0?result:LN_FAT32_READ_ONLY);return;}
            s->phase=LN_N58_FILES_OPEN;s->index=0;return;
        }
        if(s->phase==LN_N58_FILES_OPEN){
            if(result==LN_FAT32_DONE){s->file[s->index]=s->fat.file;s->found|=1u<<s->index;}
            else if(result!=LN_FAT32_NOT_FOUND){fail(s,result);return;}
            s->index++;
            if(s->index==LN_N58_SYSTEM_FILES){
                if(!file_set(s)){fail(s,LN_FAT32_CORRUPT);return;}
                s->phase=LN_N58_FILES_PROOF;
            }
            return;
        }
        if(result!=LN_FAT32_DONE){fail(s,result);return;}
        if(s->phase==LN_N58_FILES_SELECT&&!same_file(&s->fat.file,s->file+s->selected)){
            fail(s,LN_FAT32_STALE);return;
        }
        if((s->phase!=LN_N58_FILES_PROOF&&s->phase!=LN_N58_FILES_SELECT)||!s->fat.write_proven){
            fail(s,LN_FAT32_CORRUPT);return;
        }
        s->active=false;s->complete=true;s->phase=LN_N58_FILES_READY;return;
    }
    if(!generation(s))return;
    bool begun=false;
    if(s->phase==LN_N58_FILES_MOUNT){
        uint64_t first=0,count=s->config.disk_sectors;
        if(s->scale&&!ln_n58_wal_partition_range(s->mbr,s->scale,s->config.disk_sectors,&first,&count)){
            fail(s,LN_FAT32_FORMAT);return;
        }
        begun=ln_fat32_mount(&s->fat,first,count,s->generation);
    }else if(s->phase==LN_N58_FILES_OPEN)begun=ln_fat32_open(&s->fat,paths[s->index],s->generation);
    else if(s->phase==LN_N58_FILES_PROOF){
        unsigned count=0;for(unsigned n=0;n<LN_N58_SYSTEM_FILES;n++)if(s->found&(1u<<n))s->proof[count++]=s->file[n];
        begun=ln_fat32_validate_set(&s->fat,s->proof,count,s->generation);
    }else if(s->phase==LN_N58_FILES_SELECT)begun=ln_fat32_open(&s->fat,paths[s->selected],s->generation);
    if(!begun){fail(s,LN_FAT32_ARGUMENT);return;}s->pending=true;
}
bool ln_n58_wal_files_select_slot(struct ln_n58_wal_files *s,unsigned slot,uint32_t now,uint32_t timeout){
    if(!s||!s->complete||s->active||s->pending||s->error||s->phase!=LN_N58_FILES_READY||
       slot>1u||!(s->found&(1u<<slot))||!timeout||timeout>0x7fffffffu||
       !current(s)||s->adapter->pending||s->adapter->issued)return false;
    s->deadline=now+timeout;s->selected=slot;s->complete=false;s->active=true;s->phase=LN_N58_FILES_SELECT;return true;
}
