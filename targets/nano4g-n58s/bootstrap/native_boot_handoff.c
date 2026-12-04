#include "native_boot_handoff.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/linnet_boot.h"
static const uint8_t magic[8]={'L','N','N','4','N','B','H','1'};
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool identity(const uint8_t p[32]){
    uint8_t any=0,notff=0;for(unsigned n=0;n<32;n++){any|=p[n];notff|=(uint8_t)~p[n];}
    return any&&notff;
}
static bool valid(const struct ln_n58_native_boot_handoff *s){
    if(!s->root_generation||s->root_generation==UINT64_MAX||s->slot>1||!s->boot_generation||
       s->image_bytes<132||s->image_bytes>0x00400000u||s->source_bytes<256||s->source_bytes>0xffb0u||
       !identity(s->installation_id)||!identity(s->root_sha256)||!identity(s->image_sha256)||!identity(s->source_sha256))return false;
    const uint8_t *h=s->image_header;
    uint32_t profile=ln_read_le32(h+16);
    uint32_t payload=ln_read_le32(h+20),load=ln_read_le32(h+24),entry=ln_read_le32(h+28);
    if(h[0]!='L'||h[1]!='N'||h[2]!='O'||h[3]!='S'||ln_read_le16(h+4)||ln_read_le16(h+6)!=128||
       ln_read_le32(h+8)!=1285||ln_read_le32(h+12)||profile>1u||!(LN_N58_NATIVE_OS_PROFILES&(1u<<profile))||
       payload!=s->image_bytes-128||load!=0x08000000u||entry<load||(entry&3u)||entry-load>payload-4u||
       !identity(h+36)||ln_read_le32(h+124)!=ln_crc32(h,124))return false;
    for(unsigned n=68;n<124;n++)if(h[n])return false;
    return true;
}
bool ln_n58_native_boot_handoff_encode(const struct ln_n58_native_boot_handoff *s,uint8_t *out){
    if(!separate(s,sizeof(*s),out,512)||((uintptr_t)s&7u)||!valid(s))return false;
    for(unsigned n=0;n<512;n++)out[n]=0;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t fields[]={1,512,s->slot,s->boot_generation,s->image_bytes,s->source_bytes};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4*n,fields[n]);
    ln_write_le64(out+32,s->root_generation);ln_write_le32(out+40,s->source_crc);
    const uint8_t *ids[]={s->installation_id,s->root_sha256,s->image_sha256,s->source_sha256};
    for(unsigned f=0;f<4;f++)for(unsigned n=0;n<32;n++)out[48+f*32+n]=ids[f][n];
    for(unsigned n=0;n<128;n++)out[176+n]=s->image_header[n];
    ln_write_le32(out+508,ln_crc32(out,508));return true;
}
bool ln_n58_native_boot_handoff_decode(const uint8_t *wire,struct ln_n58_native_boot_handoff *out){
    if(!separate(wire,512,out,sizeof(*out))||((uintptr_t)out&7u)||!ln_bytes_equal(wire,magic,8)||
       ln_read_le32(wire+8)!=1||ln_read_le32(wire+12)!=512||ln_read_le32(wire+44)||
       ln_read_le32(wire+508)!=ln_crc32(wire,508))return false;
    for(unsigned n=304;n<508;n++)if(wire[n])return false;
    struct ln_n58_native_boot_handoff s={.slot=ln_read_le32(wire+16),.boot_generation=ln_read_le32(wire+20),
        .image_bytes=ln_read_le32(wire+24),.source_bytes=ln_read_le32(wire+28),
        .root_generation=ln_read_le64(wire+32),.source_crc=ln_read_le32(wire+40)};
    uint8_t *ids[]={s.installation_id,s.root_sha256,s.image_sha256,s.source_sha256};
    for(unsigned f=0;f<4;f++)for(unsigned n=0;n<32;n++)ids[f][n]=wire[48+f*32+n];
    for(unsigned n=0;n<128;n++)s.image_header[n]=wire[176+n];
    if(!valid(&s))return false;*out=s;return true;
}
bool ln_n58_native_boot_image_capable_progress(const uint8_t *image,unsigned bytes,
    void (*progress)(void *),void *context){
    static const uint8_t abi_magic[8]={'L','N','N','4','O','S','R','4'};
    if(bytes<192||bytes>0x00400000u||!span(image,bytes))return false;
    const struct ln_image_policy policy={.target=1285,.allowed_profiles=LN_N58_NATIVE_OS_PROFILES,
        .ram_start=0x08000000u,.ram_size=0x00400000u-LINNET_IMAGE_HEADER_SIZE};
    struct ln_image_info info;
    if(ln_image_validate_progress(image,bytes,&policy,&info,progress,context)!=LINNET_IMAGE_OK)return false;
    unsigned matches=0;
    for(unsigned at=128;at<=bytes-64;at++){
        if(progress&&!(at&4095u))progress(context);
        const uint8_t *p=image+at;
        if(!ln_bytes_equal(p,abi_magic,8)||ln_read_le32(p+8)!=1||ln_read_le32(p+12)!=64||
           ln_read_le32(p+16)!=1285||ln_read_le32(p+20)!=1||
           !ln_bytes_equal(p+24,info.build_id,32)||ln_read_le32(p+56)||ln_read_le32(p+60))continue;
        if(matches++)return false;
    }
    return matches==1;
}
bool ln_n58_native_boot_image_capable(const uint8_t *image,unsigned bytes){
    return ln_n58_native_boot_image_capable_progress(image,bytes,0,0);
}
