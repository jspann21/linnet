#include "installation.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/linnet_boot.h"
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
static bool all(const uint8_t *p,unsigned n,unsigned value){for(unsigned i=0;i<n;i++)if(p[i]!=value)return false;return true;}
static bool valid(const struct ln_n58_installation *v,bool bound){
    return v&&!(v->flags&~1u)&&!all(v->id,32,255)&&(!bound||!all(v->id,32,0))&&
        !all(v->boot_build,32,0)&&!all(v->boot_build,32,255)&&
        !all(v->boot_sha256,32,0)&&!all(v->boot_sha256,32,255)&&
        !all(v->apple_sha256,32,0)&&!all(v->apple_sha256,32,255);
}
static const uint8_t magic[]={'L','N','5','8','I','N','S','1'};
bool ln_n58_installation_encode(const struct ln_n58_installation *v,bool bound,uint8_t *out){
    if(!separate(v,sizeof(*v),out,256)||((uintptr_t)v&3u)||!valid(v,bound))return false;
    for(unsigned n=0;n<256;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={1,256,v->flags,3,1285,1};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4*n,words[n]);
    const uint8_t *fields[]={v->id,v->boot_build,v->boot_sha256,v->apple_sha256};
    for(unsigned f=0;f<4;f++)for(unsigned n=0;n<32;n++)out[32+32*f+n]=fields[f][n];
    ln_write_le32(out+252,ln_crc32(out,252));return true;
}
bool ln_n58_installation_decode(const uint8_t *data,bool bound,struct ln_n58_installation *v){
    if(!separate(data,256,v,sizeof(*v))||((uintptr_t)v&3u))return false;
    *v=(struct ln_n58_installation){0};
    for(unsigned n=0;n<8;n++)if(data[n]!=magic[n])return false;
    if(ln_read_le32(data+8)!=1u||ln_read_le32(data+12)!=256u||
       ln_read_le32(data+20)!=3u||ln_read_le32(data+24)!=1285u||ln_read_le32(data+28)!=1u||
       !all(data+160,92,255)||ln_read_le32(data+252)!=ln_crc32(data,252))return false;
    struct ln_n58_installation next={.flags=ln_read_le32(data+16)};
    uint8_t *fields[]={next.id,next.boot_build,next.boot_sha256,next.apple_sha256};
    for(unsigned f=0;f<4;f++)for(unsigned n=0;n<32;n++)fields[f][n]=data[32+32*f+n];
    if(!valid(&next,bound))return false;
    *v=next;return true;
}
