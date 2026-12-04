#include "native_wal_relocate_plan.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>

enum { CHAIN=1, FIND, FREE_OLD, ALLOCATE, DIRECTORY, FSINFO, SEAL, DONE, FAILED };
#define EOC 0x0ffffff8u
/* edit_index also carries the admitted metadata bound until SEAL. */
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    return span(a,an)&&span(b,bn)&&((uintptr_t)a+an<=(uintptr_t)b||(uintptr_t)b+bn<=(uintptr_t)a);
}
static void sha(const void *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static void plan_digest(const struct ln_n58_relocate_plan *s,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);
    static const uint8_t domain[]="LNN4RLOC1";ln_sha256_update(&h,domain,sizeof(domain)-1u);
    const uint32_t fields[]={s->global_media_first,s->count,s->destination,s->metadata_count};
    ln_sha256_update(&h,(const uint8_t *)fields,sizeof(fields));
    ln_sha256_update(&h,(const uint8_t *)&s->file,sizeof(s->file));ln_sha256_update(&h,s->fat_sha256,32u);
    ln_sha256_update(&h,(const uint8_t *)s->source,s->count*sizeof(s->source[0]));
    for(unsigned n=0;n<s->metadata_count;n++){
        uint8_t digest[32];sha(s->metadata[n],4096u,digest);
        ln_sha256_update(&h,(const uint8_t *)(s->metadata_pages+n),sizeof(s->metadata_pages[n]));
        ln_sha256_update(&h,s->before_sha256[n],32u);ln_sha256_update(&h,digest,32u);
    }
    ln_sha256_finish(&h,out);
}
bool ln_n58_relocate_plan_valid(const struct ln_n58_relocate_plan *s){
    if(!span(s,sizeof(*s))||!s->started||s->active||!s->complete||s->phase!=DONE||s->error||
       !span(s->fat,sizeof(*s->fat))||!s->count||s->count>LN_N58_RELOCATE_CLUSTERS||
       !s->metadata_count||s->metadata_count>LN_N58_RELOCATE_METADATA)return false;
    uint8_t digest[32];sha(s->fat,sizeof(*s->fat),digest);
    if(!ln_bytes_equal(digest,s->fat_sha256,32u))return false;
    plan_digest(s,digest);return ln_bytes_equal(digest,s->after_sha256,32u)!=0;
}
static bool same_file(const struct ln_fat32_file *a,const struct ln_fat32_file *b){
    return a->cluster==b->cluster&&a->size==b->size&&a->epoch==b->epoch&&
        a->directory_sector==b->directory_sector&&a->directory_offset==b->directory_offset&&a->attributes==b->attributes;
}
static bool valid_cluster(const struct ln_fat32 *f,uint32_t c){return c>=2u&&c-2u<f->clusters;}
static void fail(struct ln_n58_relocate_plan *s,int error){
    s->error=error;s->active=s->complete=false;s->phase=FAILED;
}
bool ln_n58_relocate_plan_begin(struct ln_n58_relocate_plan *s,const struct ln_fat32 *f,
    const struct ln_fat32_file *file,uint32_t first,int (*read)(void *,uint32_t,uint8_t *),void *context,unsigned limit){
    if(!span(s,sizeof(*s))||((uintptr_t)s&31u)||s->started||!span(f,sizeof(*f))||
       !span(file,sizeof(*file))||!read||!separate(s,sizeof(*s),f,sizeof(*f))||
       !separate(s,sizeof(*s),file,sizeof(*file))||!limit||limit>LN_N58_RELOCATE_METADATA||
       f->mounted!=1u||f->state||!f->write_proven||!f->proof_base_valid||
       f->proven_directory_count!=f->directory_count||f->set_count>LN_FAT32_SET_MAX||
       f->fats!=2u||!f->mirrored||f->active_fat||f->sectors_per_cluster!=8u||
       f->cluster_shift!=3u||(f->data_start&7u)||!f->clusters||
       f->clusters>0x0fffffedu||f->fat_sectors<(f->clusters+129u)/128u||
       f->fat_start<f->partition||f->data_start<f->fat_start+(uint64_t)f->fat_sectors*2u||
       !f->partition_sectors||f->partition>=f->config.disk_sectors||
       f->partition_sectors>f->config.disk_sectors-f->partition||
       f->data_start>f->partition+f->partition_sectors||
       (uint64_t)f->clusters*8u>f->partition+f->partition_sectors-f->data_start||
       (f->config.disk_sectors&7u)||f->config.disk_sectors/8u>UINT32_MAX-first||
       (f->volume_flags&0x0c000000u)!=0x0c000000u||
       file->epoch!=f->epoch||!file->size||(file->attributes&0x18u)||!valid_cluster(f,file->cluster)||
       file->directory_offset>480u||(file->directory_offset&31u)||
       file->directory_sector<f->data_start||file->directory_sector>=f->partition+f->partition_sectors||
       ((file->size-1u)/4096u)+1u>LN_N58_RELOCATE_CLUSTERS)return false;
    bool proven=false;
    for(unsigned n=0;n<f->set_count;n++)if(same_file(file,f->validated+n))proven=true;
    if(!proven)return false;
    struct ln_fat32_file retained=*file;
    *s=(struct ln_n58_relocate_plan){.fat=f,.file=retained,.read=read,.context=context,
        .global_media_first=first,.count=(retained.size-1u)/4096u+1u,.phase=CHAIN,
        .cluster=retained.cluster,.candidate=2u,.edit_index=limit,.started=true,.active=true};
    sha(f,sizeof(*f),s->fat_sha256);return true;
}
/* Fetch one mirrored FAT entry. Full 512-byte sectors must agree before an
 * edge or free cluster is accepted. Cache pages never become afterimages. */
static int entry(struct ln_n58_relocate_plan *s,uint32_t c,uint32_t *value){
    const struct ln_fat32 *f=s->fat;
    for(unsigned m=0;m<2u;m++){
        uint64_t lba=f->fat_start+(uint64_t)m*f->fat_sectors+c/128u;
        uint32_t page=(uint32_t)(lba/8u);
        if(!s->cache_valid[m]||s->cache_page[m]!=page){
            int r=s->read(s->context,page,s->cache[m]);
            if(r<0)return LN_FAT32_IO;
            if(r>1)return LN_FAT32_IO;
            if(r){s->cache_valid[m]=1u;s->cache_page[m]=page;}
            return 0;
        }
    }
    uint32_t a=(uint32_t)((f->fat_start+c/128u)&7u)*512u;
    uint32_t b=(uint32_t)((f->fat_start+f->fat_sectors+c/128u)&7u)*512u;
    if(!ln_bytes_equal(s->cache[0]+a,s->cache[1]+b,512u))return LN_FAT32_CORRUPT;
    *value=ln_read_le32(s->cache[0]+a+(c&127u)*4u)&0x0fffffffu;return 1;
}
static int metadata(struct ln_n58_relocate_plan *s,uint64_t lba,unsigned *slot){
    uint32_t page=(uint32_t)(lba/8u);
    for(unsigned n=0;n<s->metadata_count;n++)if(s->metadata_pages[n]==page){*slot=n;return 1;}
    unsigned n=s->metadata_count;
    if(n==s->edit_index)return LN_FAT32_NO_SPACE;
    int r=s->read(s->context,page,s->metadata[n]);
    if(r<0||r>1)return LN_FAT32_IO;
    if(!r)return 0;
    s->metadata_pages[n]=page;sha(s->metadata[n],4096u,s->before_sha256[n]);
    s->metadata_count++;*slot=n;return 1;
}
static int edit(struct ln_n58_relocate_plan *s,uint32_t c,uint32_t value){
    const struct ln_fat32 *f=s->fat;unsigned slot;
    uint64_t lba=f->fat_start+(uint64_t)s->edit_mirror*f->fat_sectors+c/128u;
    int r=metadata(s,lba,&slot);if(r!=1)return r;
    uint8_t *p=s->metadata[slot]+(lba&7u)*512u+(c&127u)*4u;
    ln_write_le32(p,(ln_read_le32(p)&0xf0000000u)|value);
    if(++s->edit_mirror<2u)return 0;
    s->edit_mirror=0;return 1;
}
void ln_n58_relocate_plan_poll(struct ln_n58_relocate_plan *s){
    if(!s||!s->active)return;
    const struct ln_fat32 *f=s->fat;
    if(f->mounted!=1u||f->state||!f->write_proven||f->epoch!=s->file.epoch){fail(s,LN_FAT32_STALE);return;}
    int r;uint32_t value;unsigned slot;
    switch(s->phase){
    case CHAIN:
        r=entry(s,s->cluster,&value);if(r!=1)break;
        for(unsigned n=0;n<s->index;n++)if(s->source[n]==s->cluster){fail(s,LN_FAT32_CORRUPT);return;}
        s->source[s->index++]=s->cluster;
        if(s->index==s->count){
            if(value<EOC){fail(s,LN_FAT32_CORRUPT);return;}
            s->index=0;s->phase=FIND;return;
        }
        if(!valid_cluster(f,value)){fail(s,LN_FAT32_CORRUPT);return;}
        s->cluster=value;return;
    case FIND:{
        if(!valid_cluster(f,s->candidate)){fail(s,LN_FAT32_NO_SPACE);return;}
        uint32_t page=s->global_media_first+(uint32_t)(f->data_start/8u)+s->candidate-2u;
        if(!(page&511u))s->run=0;
        r=entry(s,s->candidate,&value);if(r!=1)break;
        if(value)s->run=0;else ++s->run;
        if(s->run==s->count){
            s->destination=s->candidate+1u-s->count;s->index=0;s->phase=FREE_OLD;return;
        }
        s->candidate++;return;
    }
    case FREE_OLD:
        r=edit(s,s->source[s->index],0u);if(r!=1)break;
        if(++s->index==s->count){s->index=0;s->phase=ALLOCATE;}return;
    case ALLOCATE:
        value=s->index+1u==s->count?0x0fffffffu:s->destination+s->index+1u;
        r=edit(s,s->destination+s->index,value);if(r!=1)break;
        if(++s->index==s->count){s->index=0;s->phase=DIRECTORY;}return;
    case DIRECTORY:{
        r=metadata(s,s->file.directory_sector,&slot);if(r!=1)break;
        uint8_t *p=s->metadata[slot]+(s->file.directory_sector&7u)*512u+s->file.directory_offset;
        if(!p[0]||p[0]==0xe5u||p[11]!=s->file.attributes||
           (((uint32_t)ln_read_le16(p+20)<<16)|ln_read_le16(p+26))!=s->file.cluster||
           ln_read_le32(p+28)!=s->file.size){fail(s,LN_FAT32_STALE);return;}
        ln_write_le16(p+20,(uint16_t)(s->destination>>16));ln_write_le16(p+26,(uint16_t)s->destination);
        s->phase=FSINFO;return;
    }
    case FSINFO:{
        if(f->fsinfo==0xffffu){s->phase=SEAL;return;}
        bool backup=f->backup&&f->backup!=0xffffu;
        if(!f->fsinfo||f->fsinfo>=f->reserved||
           (backup&&(uint32_t)f->backup+f->fsinfo>=f->reserved)){fail(s,LN_FAT32_FORMAT);return;}
        uint64_t lba=f->partition+f->fsinfo+(s->fsinfo_index?f->backup:0u);
        r=metadata(s,lba,&slot);if(r!=1)break;
        uint8_t *p=s->metadata[slot]+(lba&7u)*512u;
        if(ln_read_le32(p)!=0x41615252u||ln_read_le32(p+484)!=0x61417272u||
           ln_read_le32(p+508)!=0xaa550000u){fail(s,LN_FAT32_CORRUPT);return;}
        value=ln_read_le32(p+492);
        if(value>=s->destination&&value-s->destination<s->count)ln_write_le32(p+492,UINT32_MAX);
        if(!s->fsinfo_index&&backup)s->fsinfo_index=1u;else s->phase=SEAL;return;
    }
    case SEAL:{
        uint8_t hash[32];sha(f,sizeof(*f),hash);
        if(!ln_bytes_equal(hash,s->fat_sha256,32u)){fail(s,LN_FAT32_STALE);return;}
        /* Drop unchanged FSInfo pages and bind the exact ordered sparse vector. */
        unsigned keep=0;
        for(unsigned n=0;n<s->metadata_count;n++){
            sha(s->metadata[n],4096u,hash);
            if(ln_bytes_equal(hash,s->before_sha256[n],32u))continue;
            if(keep!=n){
                s->metadata_pages[keep]=s->metadata_pages[n];
                __builtin_memcpy(s->before_sha256[keep],s->before_sha256[n],32u);
                __builtin_memcpy(s->metadata[keep],s->metadata[n],4096u);
            }
            keep++;
        }
        s->metadata_count=keep;plan_digest(s,s->after_sha256);
        s->active=false;s->complete=true;s->phase=DONE;return;
    }
    default:fail(s,LN_FAT32_ARGUMENT);return;
    }
    if(r<0)fail(s,r);
}
