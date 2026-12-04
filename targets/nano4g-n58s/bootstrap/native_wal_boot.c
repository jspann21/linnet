#include "native_wal_boot.h"
#include "native_boot_handoff.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned bytes,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,out);
}
static bool current(struct ln_n58_wal_boot *s){
    struct ln_n58_wal_files *f=s->files;struct ln_n58_wal_fat *a=f->adapter;
    return a->bound&&!a->poisoned&&a->backend.state(a->backend.context)<2u&&
        equal(a->root_sha256,s->root_sha256,32)&&equal(f->root_sha256,s->root_sha256,32)&&
        f->fat.epoch==s->epoch&&f->fat.mounted==1&&f->fat.write_proven&&
        f->fat.config.context==a&&f->fat.config.disk_sectors==a->disk_sectors;
}
static void fail(struct ln_n58_wal_boot *s,unsigned why){
    if(!s->error)s->error=why;s->complete=false;s->phase=LN_N58_BOOT_DRAIN;
    if(s->files->active)ln_n58_wal_files_cancel(s->files);
}
static bool image_valid(struct ln_n58_wal_boot *s){
    if(!ln_n58_recovery_root_decode(s->work->source_root,&s->work->boot.root,s->work->boot.projection))return false;
    const struct ln_n58_recovery_root *r=&s->work->boot.root;
    struct ln_image_info info;
    const struct ln_image_policy policy={.target=1285,.allowed_profiles=LN_N58_NATIVE_OS_PROFILES,
        .ram_start=0x08000000u,.ram_size=0x00400000u-LINNET_IMAGE_HEADER_SIZE};
    if(s->slot>1||s->bytes!=r->state.slot_bytes[s->slot]||s->bytes<132||s->bytes>s->capacity||
       ln_image_validate(s->image,s->bytes,&policy,&info)!=LINNET_IMAGE_OK||
       (s->native_abi&&!ln_n58_native_boot_image_capable(s->image,s->bytes)))return false;
    digest(s->image,s->bytes,s->image_sha256);
    return equal(s->image_sha256,r->state.slot_sha256[s->slot],32)&&
        equal(info.build_id,r->state.slot_build[s->slot],32);
}
static bool prepare(struct ln_n58_wal_boot *s){
    uint8_t sha[32];digest(s->work->source_root,4096,sha);
    if(!equal(sha,s->root_sha256,32)||!image_valid(s))return false;
    struct ln_n58_boot_change request={.kind=LN_N58_BOOT_ATTEMPT,.slot=s->slot,.valid_slots=s->valid_slots};
    static const uint8_t domain[8]={'L','N','N','4','B','O','T','1'};
    uint8_t fields[12];ln_write_le32(fields,s->slot);ln_write_le32(fields+4,s->bytes);ln_write_le32(fields+8,s->valid_slots);
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);
    ln_sha256_update(&h,s->root_sha256,32);ln_sha256_update(&h,s->image_sha256,32);
    ln_sha256_update(&h,fields,12);ln_sha256_finish(&h,request.operation_id);
    for(unsigned n=0;n<32;n++)request.expected_root_sha256[n]=s->root_sha256[n];
    return ln_n58_recovery_boot_prepare(s->work->source_root,&request,s->image,s->bytes,
        &s->work->boot,s->work->desired_root)==LN_N58_BOOT_CHANGE_PREPARED;
}
static bool begin(struct ln_n58_wal_boot *s,struct ln_n58_wal_files *f,
    uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout,struct ln_n58_wal_boot_work *w,bool native){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||s->started||!span(f,sizeof(*f))||
       f->phase!=LN_N58_FILES_READY||!f->complete||f->active||f->pending||f->error||
       !span(f->adapter,sizeof(*f->adapter))||f->adapter->pending||f->adapter->issued||
       !span(w,sizeof(*w))||((uintptr_t)w&31u)||capacity<132||capacity>0x00400000u||
       !timeout||timeout>0x7fffffffu||!separate(s,sizeof(*s),f,sizeof(*f))||
       !separate(w,sizeof(*w),s,sizeof(*s))||!separate(w,sizeof(*w),f,sizeof(*f))||
       !separate(image,capacity,s,sizeof(*s))||!separate(image,capacity,w,sizeof(*w))||
       !separate(image,capacity,f,sizeof(*f))||
       !separate(s,sizeof(*s),f->adapter,sizeof(*f->adapter))||
       !separate(w,sizeof(*w),f->adapter,sizeof(*f->adapter))||
       !separate(image,capacity,f->adapter,sizeof(*f->adapter))||
       !ln_n58_wal_io_buffer_available(f->adapter->io,s,sizeof(*s))||
       !ln_n58_wal_io_buffer_available(f->adapter->io,w,sizeof(*w))||
       !ln_n58_wal_io_buffer_available(f->adapter->io,image,capacity))return false;
    const struct ln_n58_recovery_root *r=&f->adapter->io->root;
    if(r->state.boot.attempt_pending)return false;
    for(unsigned n=0;n<2;n++)if(r->state.slot_bytes[n]>capacity||r->state.slot_bytes[n]>f->file[n].size)return false;
    struct ln_n58_wal_boot next={.files=f,.work=w,.image=image,.capacity=capacity,
        .deadline=now+timeout,.epoch=f->fat.epoch,.generation=f->fat.generation,.phase=LN_N58_BOOT_OPEN,.native_abi=native};
    for(unsigned n=0;n<32;n++)next.root_sha256[n]=f->root_sha256[n];
    if(!current(&next)||!ln_n58_recovery_root_encode(r,w->source_root,w->boot.projection))return false;
    next.started=next.active=true;*s=next;return true;
}
bool ln_n58_wal_boot_begin(struct ln_n58_wal_boot *s,struct ln_n58_wal_files *f,
    uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout,struct ln_n58_wal_boot_work *w){
    return begin(s,f,image,capacity,now,timeout,w,false);
}
bool ln_n58_wal_boot_begin_native(struct ln_n58_wal_boot *s,struct ln_n58_wal_files *f,
    uint8_t *image,unsigned capacity,uint32_t now,uint32_t timeout,struct ln_n58_wal_boot_work *w){
    return begin(s,f,image,capacity,now,timeout,w,true);
}
void ln_n58_wal_boot_cancel(struct ln_n58_wal_boot *s){if(s&&s->active)s->canceled=true;}
void ln_n58_wal_boot_poll(struct ln_n58_wal_boot *s,uint32_t now){
    if(!s||!s->active)return;
    if(s->phase==LN_N58_BOOT_DRAIN){
        if(s->files->active){ln_n58_wal_files_poll(s->files,now);return;}
        if(!ln_n58_wal_fat_drain(s->files->adapter))return;
        ln_fat32_abandon(&s->files->fat);s->pending=s->active=false;s->phase=LN_N58_BOOT_FAILED;return;
    }
    if(s->canceled||(int32_t)(now-s->deadline)>=0){fail(s,s->canceled?1u:2u);return;}
    if(!current(s)){fail(s,3);return;}
    if(s->phase==LN_N58_BOOT_OPEN){
        if(s->opened){
            ln_n58_wal_files_poll(s->files,now);
            if(s->files->active)return;
            if(s->files->error||!s->files->complete){fail(s,4);return;}
            s->opened=false;s->offset=0;s->generation=s->files->fat.generation;
            s->bytes=s->files->adapter->io->root.state.slot_bytes[s->slot];s->phase=LN_N58_BOOT_READ;return;
        }
        const struct ln_n58_recovery_root *r=&s->files->adapter->io->root;
        while(!s->selected&&s->slot<2&&!r->state.slot_bytes[s->slot])s->slot++;
        if(s->slot==2){
            s->slot=ln_boot_select(&r->state.boot,(uint8_t)s->valid_slots);s->selected=true;
            if(s->slot>1){fail(s,5);return;}
        }
        uint32_t remaining=s->deadline-now;
        s->files->generation=s->generation;
        if(!ln_n58_wal_files_select_slot(s->files,s->slot,now,remaining)){fail(s,6);return;}
        s->opened=true;return;
    }
    if(s->phase!=LN_N58_BOOT_READ){fail(s,7);return;}
    if(s->pending){
        int result=ln_fat32_poll(&s->files->fat);if(!result)return;
        s->pending=false;
        if(result!=LN_FAT32_DONE||s->files->fat.transferred!=s->chunk){fail(s,8);return;}
        s->offset+=s->chunk;return;
    }
    if(s->offset==s->bytes){
        if(s->selected){
            if(!prepare(s)){fail(s,9);return;}
            s->active=false;s->complete=true;s->phase=LN_N58_BOOT_READY;return;
        }
        if(image_valid(s))s->valid_slots|=1u<<s->slot;
        s->slot++;s->phase=LN_N58_BOOT_OPEN;return;
    }
    if(s->generation==UINT32_MAX){fail(s,10);return;}
    /* Read a cluster per window so FAT can seek its next proven cluster
     * directly. The native adapter still retires each page between polls. */
    unsigned sectors=s->files->fat.sectors_per_cluster;
    if(sectors<8u)sectors=8u;
    if(sectors>s->files->adapter->max_read)sectors=s->files->adapter->max_read;
    s->chunk=s->bytes-s->offset;if(s->chunk>sectors*512u)s->chunk=sectors*512u;
    if(!ln_fat32_read(&s->files->fat,&s->files->fat.file,s->offset,s->image+s->offset,s->chunk,++s->generation)){
        fail(s,11);return;
    }
    s->pending=true;
}
bool ln_n58_wal_boot_prepared(struct ln_n58_wal_boot *s){
    return s&&s->started&&!s->active&&!s->pending&&s->complete&&!s->error&&!s->canceled&&
        s->selected&&s->phase==LN_N58_BOOT_READY&&(s->retired||current(s))&&prepare(s);
}
bool ln_n58_wal_boot_retire(struct ln_n58_wal_boot *s){
    if(!ln_n58_wal_boot_prepared(s)||s->retired||!ln_n58_wal_fat_drain(s->files->adapter))return false;
    ln_fat32_abandon(&s->files->fat);s->retired=true;return true;
}
