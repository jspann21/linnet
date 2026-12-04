#include "native_wal_update.h"
#include "native_boot_handoff.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned bytes,uint8_t out[32],void (*progress)(void *),void *context){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update_progress(&h,p,bytes,progress,context);ln_sha256_finish(&h,out);
}
static bool same_file(const struct ln_fat32_file *a,const struct ln_fat32_file *b){
    return a->cluster==b->cluster&&a->size==b->size&&a->epoch==b->epoch&&
        a->directory_sector==b->directory_sector&&a->directory_offset==b->directory_offset&&a->attributes==b->attributes;
}
static bool current(struct ln_n58_wal_update *s){
    struct ln_n58_wal_fat *a=s->adapter;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(s->started&&(!s->fat->config.update_batch||a->bulk_staging!=s->work->staging||
       a->bulk_bytes!=sizeof(s->work->staging)))return false;
#endif
    return a->bound&&!a->poisoned&&a->writable&&a->backend.state(a->backend.context)<2u&&
        equal(a->root_sha256,s->root_sha256,32)&&
        s->fat->config.context==a&&s->fat->config.writable&&s->fat->config.disk_sectors==a->disk_sectors&&
        s->fat->epoch==s->epoch&&s->fat->mounted==1u&&s->fat->write_proven;
}
static void fail(struct ln_n58_wal_update *s,unsigned why){
    if(!s->error)s->error=why;
    s->complete=false;s->phase=LN_N58_UPDATE_DRAIN;
}
static bool generation(struct ln_n58_wal_update *s){
    if(s->generation==UINT32_MAX){fail(s,1);return false;}
    s->generation++;return true;
}
static bool prepare(struct ln_n58_wal_update *s){
    uint8_t sha[32];digest(s->image,s->bytes,sha,s->progress,s->progress_context);
    if(!equal(sha,s->image_sha256,32))return false;
    struct ln_n58_boot_change request={.kind=LN_N58_BOOT_OFFER,.slot=s->slot};
    static const uint8_t domain[8]={'L','N','N','4','U','P','D','1'};
    uint8_t identity[8];ln_write_le32(identity,s->slot);ln_write_le32(identity+4,s->bytes);
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);
    ln_sha256_update(&h,s->root_sha256,32);ln_sha256_update(&h,s->image_sha256,32);
    ln_sha256_update(&h,identity,8);ln_sha256_finish(&h,request.operation_id);
    for(unsigned n=0;n<32u;n++)request.expected_root_sha256[n]=s->root_sha256[n];
    return ln_n58_recovery_boot_prepare_progress(s->work->source_root,&request,s->image,s->bytes,
        &s->work->boot,s->work->desired_root,s->progress,s->progress_context)==LN_N58_BOOT_CHANGE_PREPARED;
}
bool ln_n58_wal_update_begin_progress(struct ln_n58_wal_update *s,struct ln_n58_wal_fat *a,
    struct ln_fat32 *fat,unsigned slot,const uint8_t *image,unsigned bytes,
    uint32_t now,uint32_t timeout,struct ln_n58_wal_update_work *w,
    void (*progress)(void *),void *context){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||s->started||s->active||s->complete||
       !span(a,sizeof(*a))||!a->bound||a->poisoned||a->pending||a->issued||!a->writable||
       !span(fat,sizeof(*fat))||fat->state||fat->result!=LN_FAT32_DONE||fat->mounted!=1u||
       !fat->write_proven||fat->set_count<3u||fat->set_count>LN_FAT32_SET_MAX||
       fat->config.context!=a||!fat->config.writable||
       fat->config.disk_sectors!=a->disk_sectors||slot>1u||bytes<132u||bytes>0x00400000u||
       !timeout||timeout>0x7fffffffu||!span(w,sizeof(*w))||((uintptr_t)w&31u)||
       !separate(s,sizeof(*s),w,sizeof(*w))||!separate(s,sizeof(*s),a,sizeof(*a))||
       !separate(w,sizeof(*w),a,sizeof(*a))||!separate(s,sizeof(*s),fat,sizeof(*fat))||
       !separate(w,sizeof(*w),fat,sizeof(*fat))||!separate(image,bytes,s,sizeof(*s))||
       !separate(image,bytes,w,sizeof(*w))||!separate(image,bytes,a,sizeof(*a))||
       !separate(image,bytes,fat,sizeof(*fat))||
       !ln_n58_wal_io_buffer_available(a->io,s,sizeof(*s))||
       !ln_n58_wal_io_buffer_available(a->io,w,sizeof(*w))||
       !ln_n58_wal_io_buffer_available(a->io,fat,sizeof(*fat))||
       !ln_n58_wal_io_buffer_available(a->io,image,bytes))return false;
    const char *expected=slot?"/.LINNET/OS1.LOS":"/.LINNET/OS0.LOS";
    for(unsigned n=0;;n++){if(fat->path[n]!=expected[n])return false;if(!expected[n])break;}
    if(fat->file.size<bytes||(fat->file.attributes&0x19u)||fat->file.epoch!=fat->epoch)return false;
    bool proven=false;
    for(unsigned n=0;n<fat->set_count;n++)if(same_file(&fat->file,fat->validated+n))proven=true;
    if(!proven)return false;
    struct ln_image_info info;
    const struct ln_image_policy policy={.target=1285,.allowed_profiles=LN_N58_NATIVE_OS_PROFILES,
        .ram_start=0x08000000u,.ram_size=0x00400000u-LINNET_IMAGE_HEADER_SIZE};
    if(ln_image_validate_progress(image,bytes,&policy,&info,progress,context)!=LINNET_IMAGE_OK)return false;
    struct ln_n58_wal_update next={.adapter=a,.fat=fat,.work=w,.file=fat->file,.image=image,
        .progress=progress,.progress_context=context,
        .slot=slot,.bytes=bytes,.epoch=fat->epoch,.generation=fat->generation,.deadline=now+timeout};
    for(unsigned n=0;n<32u;n++)next.root_sha256[n]=a->root_sha256[n];
    digest(image,bytes,next.image_sha256,progress,context);
    if(!current(&next)||!ln_n58_recovery_root_encode(&a->io->root,w->source_root,w->boot.projection)||
       !prepare(&next))return false;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    /* The entire update work object was checked disjoint from the image,
     * file, adapter and block owner above. Bind only after admission. */
    if(a->bulk_staging||fat->config.update_batch||
       !ln_n58_wal_fat_write_workspace(a,w->staging,sizeof(w->staging)))return false;
    fat->config.update_batch=true;
#endif
    next.started=next.active=true;next.phase=LN_N58_UPDATE_WRITE;*s=next;return true;
}
bool ln_n58_wal_update_begin(struct ln_n58_wal_update *s,struct ln_n58_wal_fat *a,
    struct ln_fat32 *fat,unsigned slot,const uint8_t *image,unsigned bytes,
    uint32_t now,uint32_t timeout,struct ln_n58_wal_update_work *w){
    return ln_n58_wal_update_begin_progress(s,a,fat,slot,image,bytes,now,timeout,w,0,0);
}
void ln_n58_wal_update_cancel(struct ln_n58_wal_update *s){if(s&&s->active)s->canceled=true;}
void ln_n58_wal_update_poll(struct ln_n58_wal_update *s,uint32_t now){
    if(!s||!s->active)return;
    if(s->phase==LN_N58_UPDATE_DRAIN){
        if(!ln_n58_wal_fat_drain(s->adapter))return;
        ln_fat32_abandon(s->fat);s->pending=s->active=false;s->phase=LN_N58_UPDATE_FAILED;return;
    }
    if(s->canceled||(int32_t)(now-s->deadline)>=0){fail(s,s->canceled?2u:3u);return;}
    if(!current(s)){fail(s,4);return;}
    if(s->pending){
        int result=ln_fat32_poll(s->fat);if(!result)return;
        s->pending=false;
        if(result!=LN_FAT32_DONE){fail(s,5);return;}
        if(s->phase==LN_N58_UPDATE_WRITE){
            if(s->fat->transferred!=s->bytes){fail(s,6);return;}
            s->offset=0;s->phase=LN_N58_UPDATE_READ;ln_sha256_init(&s->work->hash);return;
        }
        if(s->phase==LN_N58_UPDATE_READ){
            if(s->fat->transferred!=s->chunk){fail(s,6);return;}
            ln_sha256_update(&s->work->hash,s->work->readback,s->chunk);s->offset+=s->chunk;
            if(s->offset==s->bytes){
                uint8_t sha[32];ln_sha256_finish(&s->work->hash,sha);
                if(!equal(sha,s->image_sha256,32)){fail(s,7);return;}
                s->phase=LN_N58_UPDATE_FLUSH;
            }
            return;
        }
        if(s->phase!=LN_N58_UPDATE_FLUSH||!prepare(s)){fail(s,8);return;}
        s->active=false;s->complete=true;s->phase=LN_N58_UPDATE_PREPARED;return;
    }
    if(!generation(s))return;
    bool begun=false;
    if(s->phase==LN_N58_UPDATE_WRITE)begun=ln_fat32_write(s->fat,&s->file,0,s->image,s->bytes,s->generation);
    else if(s->phase==LN_N58_UPDATE_READ){
        s->chunk=s->bytes-s->offset;if(s->chunk>sizeof(s->work->readback))s->chunk=sizeof(s->work->readback);
        begun=ln_fat32_read(s->fat,&s->file,s->offset,s->work->readback,s->chunk,s->generation);
    }else if(s->phase==LN_N58_UPDATE_FLUSH)begun=ln_fat32_sync(s->fat,s->generation);
    if(!begun){fail(s,9);return;}
    s->pending=true;
}
bool ln_n58_wal_update_prepared(struct ln_n58_wal_update *s){
    if(!s||!s->started||s->active||s->pending||!s->complete||s->error||s->canceled||
       s->phase!=LN_N58_UPDATE_PREPARED||(!s->retired&&!current(s)))return false;
    uint8_t sha[32];digest(s->work->source_root,4096,sha,s->progress,s->progress_context);
    return equal(sha,s->root_sha256,32)&&prepare(s);
}
bool ln_n58_wal_update_retire(struct ln_n58_wal_update *s){
    if(!ln_n58_wal_update_prepared(s)||s->retired||!ln_n58_wal_fat_drain(s->adapter))return false;
    ln_fat32_abandon(s->fat);s->retired=true;return true;
}
