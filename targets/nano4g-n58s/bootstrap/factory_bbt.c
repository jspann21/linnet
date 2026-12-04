/* Original factory-record parser. Format facts: authenticated Apple N58 Disk
 * 1.0.4 special-record reader0x14afc and BBT reader0xa440/0xa48c, corroborated
 * by repeated physical BCH16 captures. Zero bits also mark boot/special blocks;
 * they are not a count of defective silicon. Unknown profiles fail closed. */
#include "factory_bbt.h"
#include "boot/include/linnet_boot.h"
#include <stddef.h>
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS) && defined(LINNET_PROFILE_RELEASE)
#include "factory_crc32.inc"
#endif
static uint32_t u32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static bool span(uintptr_t start,unsigned size){return start&&start<=UINTPTR_MAX-size;}
static bool overlaps(uintptr_t a,unsigned an,uintptr_t b,unsigned bn){return a<b+bn&&b<a+an;}
bool ln_n58_factory_bbt_decode(const uint8_t *data,const uint8_t *metadata,
    unsigned blocks,unsigned record_block,struct ln_n58_factory_bbt *out){
    uintptr_t a=(uintptr_t)data,b=(uintptr_t)metadata,c=(uintptr_t)out;
    if(!span(c,sizeof(*out))||(c&3u)||!span(a,4096)||!span(b,10)||
       overlaps(a,4096,c,sizeof(*out))||overlaps(b,10,c,sizeof(*out)))return false;
    *out=(struct ln_n58_factory_bbt){0};
    if(!blocks||blocks>8192||record_block==0||record_block>=blocks)return false;
    static const uint8_t signature[16]={'D','E','V','I','C','E','I','N','F','O','B','B','T',0,0,0};
    for(unsigned n=0;n<16;n++)if(data[n]!=signature[n])return false;
    for(unsigned n=0;n<10;n++)if(metadata[n]!=0xa5)return false;
    /* Treat this word as an opaque observed tag. Discover chip enables from
     * READID; other tag values need independent format evidence. */
    if(u32(data+16)!=4||u32(data+52)!=(blocks+7u)/8u)return false;
    struct ln_n58_factory_bbt next={.blocks=blocks,.bitmap_bytes=(blocks+7u)/8u,.record_block=record_block};
    bool ended=false,listed=false;
    for(unsigned n=0;n<8;n++){
        uint32_t block=u32(data+20+4*n);
        if(block==UINT32_MAX){ended=true;continue;}
        if(ended||!block||block>=blocks)return false;
        for(unsigned m=0;m<n;m++)if(u32(data+20+4*m)==block)return false;
        if(data[56+block/8u]&(1u<<(block%8u)))return false;
        if(block==record_block)listed=true;
        next.reserved_count++;
    }
    if(!listed||!next.reserved_count||(data[56]&1u))return false;
    for(unsigned n=0;n<56;n++)next.header[n]=data[n];
    for(unsigned n=0;n<next.bitmap_bytes;n++)next.bitmap[n]=data[56+n];
    for(unsigned n=0;n<blocks;n++)if(!(next.bitmap[n/8u]&(1u<<(n%8u))))next.excluded_count++;
    next.seal=ln_crc32((const uint8_t *)&next,offsetof(struct ln_n58_factory_bbt,seal));
    *out=next;return true;
}
static bool record_invalid(const struct ln_n58_factory_bbt *record){
    return !record||!record->blocks||record->blocks>8192||
       record->bitmap_bytes!=(record->blocks+7u)/8u||record->reserved_count>8||
       
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS) && defined(LINNET_PROFILE_RELEASE)
       (factory_crc32_update(UINT32_MAX,(const uint8_t *)record,offsetof(struct ln_n58_factory_bbt,seal))^UINT32_MAX)
#else
       ln_crc32((const uint8_t *)record,offsetof(struct ln_n58_factory_bbt,seal))
#endif
       !=record->seal;
}
static bool bitmap_excluded(const struct ln_n58_factory_bbt *record,unsigned block){
    if(!(record->bitmap[block/8u]&(1u<<(block%8u))))return true;
    for(unsigned n=0;n<record->reserved_count;n++)if(u32(record->header+20+4*n)==block)return true;
    return false;
}
bool ln_n58_factory_bbt_excluded(const struct ln_n58_factory_bbt *record,unsigned block){
    return !record||!block||block>=record->blocks||record_invalid(record)||bitmap_excluded(record,block);
}
#ifdef LINNET_N58_DEVICE_VFL
bool ln_n58_factory_bbt_pins_valid(const struct ln_n58_factory_bbt *record,const uint8_t *pins){
    if(!pins||record_invalid(record))return false;
    for(unsigned i=0;i<record->bitmap_bytes;i++)if(pins[i]&~record->bitmap[i])return false;
    return true;
}
#endif
bool ln_n58_factory_bbt_any_excluded(const struct ln_n58_factory_bbt *record,const uint16_t *blocks,unsigned count){
    if(!blocks||!count||record_invalid(record))return true;
    for(unsigned n=0;n<count;n++){
        unsigned block=blocks[n];
        if(!block||block>=record->blocks||bitmap_excluded(record,block))return true;
    }
    return false;
}
