#include "native_recovery_update.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"

#define RECOVERY_UPDATE_HEADER 96u
#define RECOVERY_IMAGE_MAX 0x100080u
static const uint8_t magic[8]={'L','N','N','4','R','U','P','1'};

static bool marker(const uint8_t *h){
    return ln_bytes_equal(h,magic,8)&&ln_read_le32(h+8)==1u&&ln_read_le32(h+12)==RECOVERY_UPDATE_HEADER;
}

bool ln_n58_native_recovery_update_tail(const uint8_t *record,unsigned bytes,const uint8_t *fallback,
    const uint8_t **recovery,struct ln_image_info *info){
    if(!record||bytes<RECOVERY_UPDATE_HEADER+132u||bytes>RECOVERY_UPDATE_HEADER+RECOVERY_IMAGE_MAX||
       !recovery||!info||!marker(record)||ln_read_le32(record+16)!=bytes-RECOVERY_UPDATE_HEADER||
       ln_read_le32(record+20)||ln_read_le32(record+88)||ln_read_le32(record+92)||
       (fallback&&!ln_bytes_equal(record+24,fallback,32))||ln_bytes_equal(record+56,record+24,32))return false;
    const uint8_t *image=record+RECOVERY_UPDATE_HEADER;
    unsigned extent=bytes-RECOVERY_UPDATE_HEADER;
    uint8_t digest[32];struct ln_sha256 hash;
    ln_sha256_init(&hash);ln_sha256_update(&hash,image,extent);ln_sha256_finish(&hash,digest);
    const struct ln_image_policy policy={.target=1285,.allowed_profiles=1,
        .ram_start=0x08000000u,.ram_size=0x100000u};
    struct ln_image_info selected;
    if(!ln_bytes_equal(digest,record+56,32)||ln_image_validate(image,extent,&policy,&selected)!=LINNET_IMAGE_OK||
       selected.load_address!=0x08000000u||selected.entry_address!=selected.load_address)return false;
    *recovery=image;*info=selected;
    return true;
}

bool ln_n58_native_recovery_update(const uint8_t *os,unsigned bytes,const uint8_t *fallback,
    const uint8_t **recovery,struct ln_image_info *info){
    if(!os||!fallback||bytes<128u+RECOVERY_UPDATE_HEADER||bytes>0x400000u)return false;
    for(unsigned n=128u;n<=bytes-RECOVERY_UPDATE_HEADER;n+=4u)
        if(marker(os+n))return ln_n58_native_recovery_update_tail(os+n,bytes-n,fallback,recovery,info);
    return false;
}
