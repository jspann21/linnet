#include "recovery_file.h"
extern bool ln_n58_nand_dma_idle(void);
extern uint32_t ln_n58_volume_pages(void);
#define STAGING ((uint8_t *)(uintptr_t)0x08800000u)
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static void fail(struct ln_n58_recovery_file *s,unsigned error){
    s->phase=LN_N58_RFILE_FAILED;s->error=error;s->active=false;s->capture.active=false;
    if(!ln_n58_nand_dma_idle())s->unsafe_latched=true;
}
static int io(void *context,enum ln_fat32_io operation,uint64_t lba,uint8_t *data,uint32_t epoch){
    struct ln_n58_recovery_file *s=context;
    if(operation!=LN_FAT32_READ||!s->active||epoch!=s->capture.epoch||
       ln_n58_volume_source_epoch()!=s->capture.mapping_epoch||lba<s->media_first||lba>=s->media_end||lba>UINT32_MAX)return -1;
    struct ln_n58_volume_source source;
    if(ln_n58_volume_read512_source((uint32_t)lba,s->capture.mapping_epoch,data,&source)!=1)return -1;
    if(s->phase==LN_N58_RFILE_READ&&lba>=s->fat.data_start){
        if(s->data_seen||!s->pending||s->fat.transferred||
           !ln_n58_recovery_capture_add(&s->capture,s->capture.epoch,s->offset,&source,data,s->chunk))return -1;
        s->data_seen=true;
    }
    return 1;
}
static bool begin(struct ln_n58_recovery_file *s,const void *head,unsigned head_bytes,
    const struct ln_n58_recovery_root *root,const struct ln_n58_recovery_installation *installation,
    const uint8_t *nonce,uint32_t epoch,uint64_t partition,uint64_t sectors,
    struct ln_n58_recovery_slice *slices,unsigned capacity,uint8_t *table,bool provisional){
    if(!capacity||capacity>1024u||((uintptr_t)s&7u)||((uintptr_t)head&7u)||
       ((uintptr_t)installation&3u)||((uintptr_t)slices&3u))return false;
    const void *p[]={s,head,installation,nonce,slices,table,STAGING};
    const unsigned n[]={sizeof(*s),head_bytes,sizeof(*installation),32,capacity*sizeof(*slices),LN_N58_RECOVERY_MAP_MAX,0x00400000u};
    for(unsigned a=0;a<7;a++)for(unsigned b=0;b<a;b++)if(!separate(p[a],n[a],p[b],n[b]))return false;
    if(s->active||s->unsafe_latched||!ln_n58_nand_dma_idle())return false;
    uint64_t first=(uint64_t)root->state.media_first_page*8u,
        end=first+(uint64_t)root->state.media_pages*8u,disk=(uint64_t)ln_n58_volume_pages()*8u;
    uint32_t mapping=ln_n58_volume_source_epoch();
    if(!sectors||partition<first||partition>=end||sectors>end-partition||end>disk||!mapping)return false;
    uint32_t previous=s->capture.epoch;
    *s=(struct ln_n58_recovery_file){.table=table,.media_first=first,.media_end=end,.installation=*installation};
    s->capture.epoch=previous;
    bool captured=provisional?
        ln_n58_recovery_capture_proposal_begin(&s->capture,root,installation,nonce,epoch,mapping,slices,capacity):
        ln_n58_recovery_capture_begin(&s->capture,head,installation,nonce,mapping,slices,capacity);
    if(!captured){fail(s,1);return false;}
    const struct ln_fat32_config config={.io=io,.context=s,.disk_sectors=disk,.writable=false};
    ln_fat32_init(&s->fat,&config);s->active=true;s->phase=LN_N58_RFILE_MOUNT;
    if(!ln_fat32_mount(&s->fat,partition,sectors,s->capture.epoch)){fail(s,2);return false;}
    return true;
}
bool ln_n58_recovery_file_begin(struct ln_n58_recovery_file *s,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_installation *installation,
    const uint8_t *nonce,uint64_t partition,uint64_t sectors,
    struct ln_n58_recovery_slice *slices,unsigned capacity,uint8_t *table){
    if(!span(h,sizeof(*h))||((uintptr_t)h&7u))return false;
    return begin(s,h,sizeof(*h),&h->latest,installation,nonce,0,partition,sectors,slices,capacity,table,false);
}
bool ln_n58_recovery_file_proposal_begin(struct ln_n58_recovery_file *s,
    const struct ln_n58_recovery_root *root,const struct ln_n58_recovery_installation *installation,
    const uint8_t *nonce,uint32_t epoch,uint64_t partition,uint64_t sectors,
    struct ln_n58_recovery_slice *slices,unsigned capacity,uint8_t *table){
    if(!span(root,sizeof(*root))||((uintptr_t)root&7u))return false;
    return begin(s,root,sizeof(*root),root,installation,nonce,epoch,partition,sectors,slices,capacity,table,true);
}
void ln_n58_recovery_file_poll(struct ln_n58_recovery_file *s){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->unsafe_latched)return;
    if(!ln_n58_nand_dma_idle()||ln_n58_volume_source_epoch()!=s->capture.mapping_epoch){fail(s,3);return;}
    if(s->phase==LN_N58_RFILE_READ&&!s->pending){
        if(s->offset==s->installation.recovery_bytes){
            if(!ln_n58_recovery_installation_image(&s->installation,STAGING,s->offset,&s->image)||
               !(s->table_bytes=ln_n58_recovery_capture_finish(&s->capture,s->capture.epoch,s->table,LN_N58_RECOVERY_MAP_MAX))){fail(s,8);return;}
            s->active=false;s->phase=LN_N58_RFILE_READY;return;
        }
        s->chunk=s->installation.recovery_bytes-s->offset;if(s->chunk>512u)s->chunk=512u;
        s->data_seen=false;
        if(!ln_fat32_read(&s->fat,&s->file,s->offset,STAGING+s->offset,s->chunk,s->capture.epoch)){fail(s,6);return;}
        s->pending=true;
    }
    int result=ln_fat32_poll(&s->fat);if(!result)return;
    if(result!=LN_FAT32_DONE){fail(s,4);return;}
    if(s->phase==LN_N58_RFILE_MOUNT){
        if(s->fat.mounted!=1||!ln_fat32_open_readonly(&s->fat,0,"/.LINNET/RECOVERY.LOS",s->capture.epoch)){fail(s,5);return;}
        s->phase=LN_N58_RFILE_OPEN;
    }else if(s->phase==LN_N58_RFILE_OPEN){
        s->file=s->fat.file;
        if(s->file.size!=s->installation.recovery_bytes){fail(s,5);return;}
        s->phase=LN_N58_RFILE_READ;
    }else if(s->phase==LN_N58_RFILE_READ){
        if(!s->pending||!s->data_seen||s->fat.transferred!=s->chunk){fail(s,7);return;}
        s->offset+=s->chunk;s->pending=false;
    }else fail(s,9);
}
