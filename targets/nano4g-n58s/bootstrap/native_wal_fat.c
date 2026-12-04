#include "native_wal_fat.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
extern uint32_t ln_time_us(void);
static int fail(struct ln_n58_wal_fat *a){
    a->poisoned=true;if(a->issued)ln_n58_wal_io_cancel(a->io);return LN_FAT32_IO;
}
static bool same_root(struct ln_n58_wal_fat *a){
    return a->io->opened&&!a->io->fenced&&!a->io->unsafe_latched&&
        ln_bytes_equal(a->root_sha256,a->io->root_sha256,32)&&
        ln_bytes_equal(a->root_sha256,a->io->mount->root->latest_digest,32)&&
        a->io->epoch==a->io->mount->source->epoch&&
        a->disk_sectors==(uint64_t)a->io->live->policy.context.media_pages*8u;
}
static int transfer(void *context,enum ln_fat32_io op,uint64_t sector,uint8_t *buffer,
    uint32_t sectors,uint32_t generation){
    struct ln_n58_wal_fat *a=context;
    if(!a||!a->bound||a->poisoned)return LN_FAT32_IO;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    unsigned bulk_bytes=a->bulk_bytes;
    if(a->bulk_staging?(bulk_bytes!=16384u&&bulk_bytes!=32768u&&bulk_bytes!=4096u*LN_N58_WAL_RUN_PAGES):bulk_bytes!=0)return fail(a);
#else
    const unsigned bulk_bytes=32768u;
#endif
    if(a->pending){
        if(a->op!=(unsigned)op||a->sector!=sector||a->buffer!=buffer||a->sectors!=sectors||a->generation!=generation)return fail(a);
    }else{
        if(!generation)return LN_FAT32_ARGUMENT;
        if(op==LN_FAT32_FLUSH){if(sector||sectors||buffer)return LN_FAT32_ARGUMENT;}
        else if((op!=LN_FAT32_READ&&op!=LN_FAT32_WRITE)||!sectors||
            sectors>(op==LN_FAT32_WRITE?(a->bulk_staging?bulk_bytes/512u:8u):a->max_read)||
            (op==LN_FAT32_WRITE&&sectors>8u&&((sector&7u)||(sectors&7u)))||sector>=a->disk_sectors||sectors>a->disk_sectors-sector||
            !separate(buffer,sectors*512u,a,sizeof(*a)))return LN_FAT32_ARGUMENT;
        if(op!=LN_FAT32_READ&&!a->writable)return LN_FAT32_READ_ONLY;
        unsigned state=a->backend.state(a->backend.context);
        if(state==0)return LN_FAT32_BUSY;
        if(state!=1||!same_root(a))return fail(a);
        if(op!=LN_FAT32_FLUSH&&!ln_n58_wal_io_buffer_available(a->io,buffer,sectors*512u))return fail(a);
        if(a->bulk_staging&&sectors>8u&&
           !ln_n58_wal_io_buffer_available(a->io,a->bulk_staging,bulk_bytes))return fail(a);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(a->bulk_staging&&op!=LN_FAT32_FLUSH&&
           !separate(buffer,sectors*512u,a->bulk_staging,bulk_bytes))return fail(a);
#endif
        a->op=op;a->sector=sector;a->sectors=sectors;a->buffer=buffer;a->generation=generation;
        a->completed=0;a->pending=true;
    }
    if(a->issued){
        struct ln_n58_wal_io_result result;
        if(!ln_n58_wal_io_take(a->io,&result)){
            if(a->backend.state(a->backend.context)>1)return fail(a);
            return LN_FAT32_BUSY;
        }
        a->issued=false;
        if(result.error||result.fenced||result.unsafe_latched||result.sectors_done!=a->chunk||!same_root(a)){
            /* A failed page-spanning write may have durably retired its first
             * slice. Preserve that count for the ordinary block adapter.
             * Failed READ staging is never copied into the caller. */
            if(op==LN_FAT32_WRITE&&result.sectors_done<=a->chunk)a->completed+=result.sectors_done;
            return fail(a);
        }
        if(op==LN_FAT32_READ){
            const uint8_t *staging=a->chunk>8u?a->bulk_staging:a->staging;
            __builtin_memcpy(a->buffer+a->completed*512u,staging,a->chunk*512u);
        }
        a->completed+=a->chunk;
        if(op==LN_FAT32_FLUSH||a->completed==a->sectors){a->pending=false;a->buffer=0;return LN_FAT32_DONE;}
        return LN_FAT32_BUSY;
    }
    unsigned state=a->backend.state(a->backend.context);
    if(state==0)return LN_FAT32_BUSY;
    if(state!=1||!same_root(a))return fail(a);
    uint64_t first=op==LN_FAT32_FLUSH?0:a->sector+a->completed;
    unsigned count=a->sectors-a->completed,available=8u-(unsigned)(first&7u);
    if(op==LN_FAT32_WRITE&&a->bulk_staging&&!(first&7u)&&count>=16u)available=bulk_bytes/512u;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(op==LN_FAT32_READ&&a->bulk_staging&&!(first&7u)&&count>=16u){
        available=count&~7u;
        if(available>bulk_bytes/512u)available=bulk_bytes/512u;
    }
#endif
    if(count>available)count=available;
    uint8_t *staging=count>8u?a->bulk_staging:a->staging;
    if(op==LN_FAT32_WRITE){
        if(!ln_n58_wal_io_write_fits(a->io,first,count)){
            /* A completed new lease with no room is not a reason for an
             * endless sequence of rotations. No user transfer was accepted. */
            if(a->waiting_rotation){a->poisoned=true;return LN_FAT32_NO_SPACE;}
            uint32_t previous=a->io->epoch;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
            if(a->backend.rotate_pages){
                unsigned pages=((unsigned)(first&7u)+count+7u)/8u;
                if(!a->backend.rotate_pages(a->backend.context,pages))return fail(a);
            }else
#endif
            if(!a->backend.rotate||!a->backend.rotate(a->backend.context))return fail(a);
            a->rotation_epoch=previous;a->waiting_rotation=true;
            return LN_FAT32_BUSY;
        }
        if(a->waiting_rotation&&a->io->epoch<=a->rotation_epoch)return fail(a);
        a->waiting_rotation=false;
        __builtin_memcpy(staging,a->buffer+a->completed*512u,count*512u);
    }
    if(!ln_n58_wal_io_start(a->io,(enum ln_n58_wal_io_op)op,first,count,
        op==LN_FAT32_FLUSH?0:staging,ln_time_us(),a->timeout))return fail(a);
    a->chunk=count;a->issued=true;return LN_FAT32_BUSY;
}
static int single(void *context,enum ln_fat32_io op,uint64_t sector,uint8_t *buffer,uint32_t generation){
    return transfer(context,op,sector,buffer,op==LN_FAT32_FLUSH?0:1,generation);
}
bool ln_n58_wal_fat_bind(struct ln_n58_wal_fat *a,struct ln_n58_wal_io *io,
    const struct ln_n58_wal_fat_backend *backend,bool writable,unsigned max_read,uint32_t timeout,
    struct ln_fat32_config *out){
    if(!span(a,sizeof(*a))||((uintptr_t)a&31u)||a->bound||a->pending||a->issued||a->poisoned||
       !span(backend,sizeof(*backend))||!backend->state||!io||!max_read||max_read>256u||
       !timeout||timeout>0x7fffffffu||!span(out,sizeof(*out))||
       !separate(a,sizeof(*a),backend,sizeof(*backend))||!separate(a,sizeof(*a),out,sizeof(*out))||
       !ln_n58_wal_io_buffer_available(io,a,sizeof(*a))||!ln_n58_wal_io_buffer_available(io,out,sizeof(*out))||
       backend->state(backend->context)!=1)return false;
    *a=(struct ln_n58_wal_fat){.io=io,.backend=*backend,.writable=writable,.max_read=max_read,.timeout=timeout,
        .bound=true,.disk_sectors=(uint64_t)io->live->policy.context.media_pages*8u};
    for(unsigned n=0;n<32u;n++)a->root_sha256[n]=io->root_sha256[n];
    *out=(struct ln_fat32_config){.io=single,.sectors_io=transfer,.context=a,.disk_sectors=a->disk_sectors,.writable=writable};
    return true;
}
bool ln_n58_wal_fat_drain(struct ln_n58_wal_fat *a){
    if(!a||!a->bound)return false;
    a->poisoned=true;
    if(a->issued){
        ln_n58_wal_io_cancel(a->io);
        struct ln_n58_wal_io_result result;
        if(!ln_n58_wal_io_take(a->io,&result))return false;
        a->issued=false;
    }
    a->pending=false;a->buffer=0;return true;
}

bool ln_n58_wal_fat_write_workspace(struct ln_n58_wal_fat *a,uint8_t *workspace,unsigned bytes){
    if(!span(a,sizeof(*a))||!a->bound||!a->writable||a->pending||a->issued||a->poisoned||
       (bytes!=32768u
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        &&bytes!=16384u&&bytes!=4096u*LN_N58_WAL_RUN_PAGES
#endif
       )||((uintptr_t)workspace&31u)||!separate(workspace,bytes,a,sizeof(*a))||
       !same_root(a)||!ln_n58_wal_io_buffer_available(a->io,workspace,bytes))return false;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    a->bulk_bytes=bytes;
#endif
    a->bulk_staging=workspace;return true;
}
