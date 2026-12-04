#include "native_wal_relocate_commit.h"
#include "boot/include/linnet_bytes.h"
#include <stddef.h>
enum { VERIFY_DATA=1,VERIFY_METADATA,COMMIT,DONE,FAILED };
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    return span(a,an)&&span(b,bn)&&((uintptr_t)a+an<=(uintptr_t)b||(uintptr_t)b+bn<=(uintptr_t)a);
}
static void sha(const void *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool matches(const void *p,unsigned n,const uint8_t expected[32]){
    uint8_t hash[32];sha(p,n,hash);return ln_bytes_equal(hash,expected,32u)!=0;
}
static bool geometry(const struct ln_fat32 *a,const struct ln_fat32 *b){
    return a->config.disk_sectors==b->config.disk_sectors&&a->partition==b->partition&&
        a->partition_sectors==b->partition_sectors&&a->fat_start==b->fat_start&&a->data_start==b->data_start&&
        a->total==b->total&&a->fat_sectors==b->fat_sectors&&a->clusters==b->clusters&&a->root==b->root&&
        a->volume_flags==b->volume_flags&&a->fsinfo==b->fsinfo&&a->backup==b->backup&&a->reserved==b->reserved&&
        a->sectors_per_cluster==b->sectors_per_cluster&&a->cluster_shift==b->cluster_shift&&
        a->fats==b->fats&&a->mirrored==b->mirrored&&a->active_fat==b->active_fat;
}
static bool file_proven(const struct ln_fat32 *f,const struct ln_fat32_file *file){
    if(f->state||f->mounted!=1u||!f->write_proven||!f->proof_base_valid||
       f->directory_count!=f->proven_directory_count||f->set_count>LN_FAT32_SET_MAX)return false;
    for(unsigned n=0;n<f->set_count;n++){
        const struct ln_fat32_file *p=f->validated+n;
        if(p->epoch==f->epoch&&p->cluster==file->cluster&&p->size==file->size&&
           p->directory_sector==file->directory_sector&&p->directory_offset==file->directory_offset&&
           p->attributes==file->attributes)return true;
    }return false;
}
static void fail(struct ln_n58_relocate_commit *s,int error){
    s->error=error;s->active=s->complete=false;s->phase=FAILED;
    s->unsafe_latched=s->unsafe_latched||s->io->unsafe_latched||s->mutation.unsafe_latched;
}
static bool retained(const struct ln_n58_relocate_commit *s){
    /* Payload staging scratch is no longer an input. The fresh independent
     * destination hash proves its result; bind only the small terminal receipt. */
    return matches(s->stage,offsetof(struct ln_n58_relocate_stage,payload),s->stage_sha256)&&
        matches(s->fresh_fat,sizeof(*s->fresh_fat),s->fat_sha256)&&
        ln_n58_relocate_plan_valid(s->stage->plan);
}
bool ln_n58_relocate_commit_begin(struct ln_n58_relocate_commit *s,
    const struct ln_n58_relocate_stage *stage,const struct ln_n58_wal_files *files,struct ln_n58_wal_io *io){
    if(!span(files,sizeof(*files)))return false;
    const struct ln_fat32 *fat=&files->fat;
    if(!span(s,sizeof(*s))||((uintptr_t)s&31u)||s->started||
       !separate(s,sizeof(*s),stage,sizeof(*stage))||!span(fat,sizeof(*fat))||
       !span(io,sizeof(*io))||!stage->started||stage->active||!stage->complete||stage->pending||
       stage->error||stage->unsafe_latched||stage->canceled||!ln_n58_relocate_plan_valid(stage->plan)||
       !separate(s,sizeof(*s),stage->plan,sizeof(*stage->plan))||
       !separate(s,sizeof(*s),stage->plan->fat,sizeof(*fat))||!separate(s,sizeof(*s),fat,sizeof(*fat))||
       !io->opened||io->epoch<=stage->epoch||io->epoch==UINT32_MAX||io->have_head||
       !span(io->live,sizeof(*io->live))||!span(io->mount,sizeof(*io->mount))||
       io->live->mutation_started||io->live->pending_head||io->live->head_owner||io->live->head_generation||
       !ln_n58_wal_io_buffer_available(io,s,sizeof(*s))||
       !ln_n58_wal_io_buffer_available(io,stage,sizeof(*stage))||
       !ln_n58_wal_io_buffer_available(io,stage->plan,sizeof(*stage->plan))||
       !ln_n58_wal_io_buffer_available(io,files,sizeof(*files))||
       files->active||files->pending||!files->complete||files->phase!=LN_N58_FILES_READY||
       files->error||(files->found&7u)!=7u||!span(files->adapter,sizeof(*files->adapter))||files->adapter->io!=io||
       !files->adapter->bound||files->adapter->poisoned||files->adapter->pending||files->adapter->issued||
       files->adapter->waiting_rotation||files->adapter->buffer||
       !ln_bytes_equal(files->root_sha256,io->root_sha256,32u)||
       files->file[2].epoch!=fat->epoch||stage->verified!=stage->plan->file.size||
       files->file[2].cluster!=stage->plan->file.cluster||files->file[2].size!=stage->plan->file.size||
       files->file[2].directory_sector!=stage->plan->file.directory_sector||
       files->file[2].directory_offset!=stage->plan->file.directory_offset||
       files->file[2].attributes!=stage->plan->file.attributes||
       !geometry(fat,stage->plan->fat)||!file_proven(fat,&stage->plan->file)||
       stage->plan->metadata_count>LN_N58_WAL_RUN_PAGES||
       stage->plan->global_media_first!=io->live->policy.context.media_first_page||
       fat->config.disk_sectors!=(uint64_t)io->live->policy.context.media_pages*8u||
       stage->plan->file.size!=io->root.recovery_bytes||
       !ln_bytes_equal(stage->expected_sha256,io->root.recovery_sha256,32u)||
       io->root.state.boot.attempt_pending||io->root.state.boot.confirmed_slot>1u)return false;
    *s=(struct ln_n58_relocate_commit){.stage=stage,.fresh_fat=fat,.io=io,.epoch=io->epoch,
        .phase=VERIFY_DATA,.started=true,.active=true};
    sha(stage,offsetof(struct ln_n58_relocate_stage,payload),s->stage_sha256);sha(fat,sizeof(*fat),s->fat_sha256);
    ln_sha256_init(&s->hash);return true;
}
void ln_n58_relocate_commit_poll(struct ln_n58_relocate_commit *s,uint32_t now){
    if(!s||!s->active)return;
    if(s->phase==COMMIT){
        if(!retained(s)){fail(s,LN_FAT32_STALE);return;}
        if(!ln_n58_wal_mutate_step(&s->mutation,s->epoch)){fail(s,LN_FAT32_IO);return;}
        if(s->mutation.complete){s->active=false;s->complete=true;s->phase=DONE;}return;
    }
    const struct ln_n58_relocate_plan *p=s->stage->plan;
    if(s->pending){
        ln_n58_wal_io_poll(s->io,now);
        struct ln_n58_wal_io_result result;if(!ln_n58_wal_io_take(s->io,&result))return;
        s->pending=false;
        if(result.error||result.sectors_done!=8u){fail(s,LN_FAT32_IO);return;}
        if(!retained(s)){fail(s,LN_FAT32_STALE);return;}
        if(s->phase==VERIFY_DATA){
            unsigned count=p->file.size-s->index*4096u;if(count>4096u)count=4096u;
            ln_sha256_update(&s->hash,s->readback,count);
            if(++s->index==p->count){
                uint8_t digest[32];ln_sha256_finish(&s->hash,digest);
                if(!ln_bytes_equal(digest,s->stage->expected_sha256,32u)){fail(s,LN_FAT32_CORRUPT);return;}
                s->index=0;s->phase=VERIFY_METADATA;
            }
        }else{
            if(!matches(s->readback,4096u,p->before_sha256[s->index])){fail(s,LN_FAT32_STALE);return;}
            s->index++;
        }return;
    }
    if(!retained(s)){fail(s,LN_FAT32_STALE);return;}
    if(s->phase==VERIFY_METADATA&&s->index==p->metadata_count){
        /* A private scatter HEAD is never installed with contiguous adoption.
         * Retire ordinary IO only after its accepted mutation has consumed the
         * fresh lease. All later exposure requires full independent recovery. */
        if(!ln_n58_wal_mutate_begin_scatter(&s->mutation,s->io->live,p->metadata_pages,
            p->metadata[0],p->metadata_count,&s->work)){fail(s,LN_FAT32_IO);return;}
        s->io->opened=false;s->writer_retired=true;s->phase=COMMIT;return;
    }
    uint32_t page=s->phase==VERIFY_DATA?(uint32_t)(p->fat->data_start/8u)+p->destination+s->index-2u:
        p->metadata_pages[s->index];
    if(!ln_n58_wal_io_start(s->io,LN_N58_WAL_IO_READ,(uint64_t)page*8u,8u,s->readback,now,30000000u)){
        fail(s,LN_FAT32_IO);return;
    }s->pending=true;
}
