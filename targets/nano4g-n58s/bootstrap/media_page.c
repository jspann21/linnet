/* Linnet-owned physical media framing and BCH publication. Format facts are
 * recorded in ../storage.md; no FTL implementation or NAND policy lives here. */
#include "media_page.h"
#include "bch.h"
#include "storage_timing.h"
static bool geometry(unsigned physical,unsigned parity){
    return (physical==4224u||physical==4314u)&&(parity==13u||parity==26u)&&
        10u+8u*(512u+parity)<=physical;
}
static bool disjoint(const void *a,unsigned na,const void *b,unsigned nb){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    if(!a||!b||na>UINTPTR_MAX-x||nb>UINTPTR_MAX-y)return false;
    return x+na<=y||y+nb<=x;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
struct ln_n58_storage_time ln_n58_page_encode_time;
static bool page_encode(
#else
bool ln_n58_media_page_encode(
#endif
const uint8_t data[4096],const uint8_t metadata[10],
                              unsigned parity,uint8_t *raw,unsigned physical){
    if(!geometry(physical,parity)||!disjoint(raw,physical,data,4096)||
       !disjoint(raw,physical,metadata,10))return false;
    const unsigned used=10u+8u*(512u+parity);
    for(unsigned n=used;n<physical;n++)raw[n]=255;
    for(unsigned n=0;n<10;n++)raw[n]=metadata[n];
    for(unsigned sector=0;sector<8;sector++){
        unsigned offset=10u+sector*(512u+parity);
        __builtin_memcpy(raw+offset+parity,data+512u*sector,512u);
        if(!ln_n58_bch_encode(raw+offset+parity,raw,sector?0:10,raw+offset,parity))return false;
    }
    return true;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_media_page_encode(const uint8_t *data,const uint8_t *metadata,unsigned parity,uint8_t *raw,unsigned physical){
    uint32_t begin=ln_time_us();bool result=page_encode(data,metadata,parity,raw,physical);
    ln_n58_storage_time_add(&ln_n58_page_encode_time,begin);return result;
}
#endif

#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
struct ln_n58_storage_time ln_n58_page_decode_time;
static int page_decode(uint8_t *raw,unsigned physical,unsigned parity,
#else
int ln_n58_media_page_decode(uint8_t *raw,unsigned physical,unsigned parity,
#endif
                             bool correct,uint8_t data[4096]){
    if(!geometry(physical,parity)||!disjoint(raw,physical,data,4096))return -1;
    unsigned total=0;
    for(unsigned sector=0;sector<8;sector++){
        unsigned offset=10u+sector*(512u+parity);
        if(correct){
#ifdef LINNET_N58_BCH_FAST
            int bits=ln_n58_bch_correct(raw+offset+parity,raw,sector?0:10,raw+offset,parity);
            if(bits<0)return -1;
            total+=(unsigned)bits;
#else
            return -1;
#endif
        }else if(!ln_n58_bch_exact(raw+offset+parity,raw,sector?0:10,raw+offset,parity))return -1;
    }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    /* All eight BCH checks completed; raw and logical buffers were checked
     * disjoint at admission. Each gather copies exactly one logical sector. */
    for(unsigned sector=0;sector<8;sector++)
        __builtin_memcpy(data+512u*sector,raw+10u+sector*(512u+parity)+parity,512);
#else
    for(unsigned sector=0;sector<8;sector++)for(unsigned n=0;n<512;n++)
        data[512u*sector+n]=raw[10u+sector*(512u+parity)+parity+n];
#endif
    return (int)total;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
int ln_n58_media_page_decode(uint8_t *raw,unsigned physical,unsigned parity,bool correct,uint8_t *data){
    uint32_t begin=ln_time_us();
    int result=page_decode(raw,physical,parity,correct,data);
    ln_n58_storage_time_add(&ln_n58_page_decode_time,begin);
    return result;
}
#endif
