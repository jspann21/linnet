#include "recovery_installation.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool all(const uint8_t *p,unsigned n,unsigned v){for(unsigned i=0;i<n;i++)if(p[i]!=v)return false;return true;}
static bool identity(const uint8_t *p){return !all(p,32,0)&&!all(p,32,255);}
static bool equal(const uint8_t *a,const uint8_t *b){return ln_bytes_equal(a,b,32)!=0;}
static bool valid(const struct ln_n58_recovery_installation *v,bool bound){
    return v&&!(v->flags&~1u)&&!all(v->id,32,255)&&(!bound||!all(v->id,32,0))&&
        v->wal_abi==1u&&v->pin_policy==1u&&v->recovery_bytes>=132u&&v->recovery_bytes<=0x00100080u&&
        v->entry_address>=0x08000000u&&!(v->entry_address&3u)&&
        v->entry_address-0x08000000u<=v->recovery_bytes-132u&&
        identity(v->recovery_build)&&identity(v->recovery_sha256)&&identity(v->apple_sha256);
}
bool ln_n58_recovery_installation_encode(const struct ln_n58_recovery_installation *v,bool bound,uint8_t *out){
    if(!separate(v,sizeof(*v),out,256)||((uintptr_t)v&3u)||!valid(v,bound))return false;
    const uint8_t magic[]={'L','N','5','8','I','N','S','2'};
    for(unsigned n=0;n<256;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={2,256,v->flags,4,1285,1};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4*n,words[n]);
    const uint8_t *fields[]={v->id,v->recovery_build,v->recovery_sha256,v->apple_sha256};
    for(unsigned f=0;f<4;f++)for(unsigned n=0;n<32;n++)out[32+32*f+n]=fields[f][n];
    const uint32_t policy[]={v->wal_abi,v->pin_policy,v->recovery_bytes,0x08000000u,v->entry_address,0x00100000u,1};
    for(unsigned n=0;n<7;n++)ln_write_le32(out+160+4*n,policy[n]);
    ln_write_le32(out+252,ln_crc32(out,252));return true;
}
bool ln_n58_recovery_installation_decode(const uint8_t *data,bool bound,struct ln_n58_recovery_installation *v){
    if(!separate(data,256,v,sizeof(*v))||((uintptr_t)v&3u))return false;
    const uint8_t magic[]={'L','N','5','8','I','N','S','2'};
    if(!ln_bytes_equal(data,magic,8)||ln_read_le32(data+8)!=2u||ln_read_le32(data+12)!=256u||
       ln_read_le32(data+20)!=4u||ln_read_le32(data+24)!=1285u||ln_read_le32(data+28)!=1u||
       ln_read_le32(data+172)!=0x08000000u||ln_read_le32(data+180)!=0x00100000u||
       ln_read_le32(data+184)!=1u||!all(data+188,64,255)||ln_read_le32(data+252)!=ln_crc32(data,252))return false;
    struct ln_n58_recovery_installation next={.flags=ln_read_le32(data+16),.wal_abi=ln_read_le32(data+160),
        .pin_policy=ln_read_le32(data+164),.recovery_bytes=ln_read_le32(data+168),.entry_address=ln_read_le32(data+176)};
    uint8_t *fields[]={next.id,next.recovery_build,next.recovery_sha256,next.apple_sha256};
    for(unsigned f=0;f<4;f++)for(unsigned n=0;n<32;n++)fields[f][n]=data[32+32*f+n];
    if(!valid(&next,bound))return false;
    *v=next;return true;
}
bool ln_n58_recovery_installation_matches(const struct ln_n58_recovery_installation *v,const struct ln_n58_recovery_root *r){
    if(!span(v,sizeof(*v))||!span(r,sizeof(*r))||((uintptr_t)v&3u)||((uintptr_t)r&7u)||
       !valid(v,true)||!ln_n58_recovery_root_same_membership(r,r))return false;
    return v->wal_abi==r->wal_abi&&v->pin_policy==r->pin_policy&&v->recovery_bytes==r->recovery_bytes&&
        equal(v->id,r->state.installation_id)&&equal(v->recovery_build,r->recovery_build)&&
        equal(v->recovery_sha256,r->recovery_sha256)&&equal(v->apple_sha256,r->state.apple_sha256);
}
bool ln_n58_recovery_installation_find(const uint8_t *source,unsigned bytes,
    struct ln_n58_recovery_installation *v){
    if(bytes<256u||bytes>0xffb0u||!separate(source,bytes,v,sizeof(*v))||((uintptr_t)v&3u))return false;
    struct ln_n58_recovery_installation candidate,selected;unsigned count=0;
    static const uint8_t magic[]={'L','N','5','8','I','N','S','2'};
    for(unsigned n=0;n<=bytes-256u;n++)if(ln_bytes_equal(source+n,magic,8)&&
        ln_n58_recovery_installation_decode(source+n,true,&candidate)){
        if(count++)return false;selected=candidate;
    }
    if(count!=1u)return false;*v=selected;return true;
}
bool ln_n58_recovery_installation_image(const struct ln_n58_recovery_installation *v,
    const uint8_t *image,unsigned bytes,struct ln_image_info *info){
    if(!separate(v,sizeof(*v),info,sizeof(*info))||!separate(v,sizeof(*v),image,bytes)||
       !separate(image,bytes,info,sizeof(*info))||(((uintptr_t)v|(uintptr_t)info)&3u)||
       !valid(v,true)||bytes!=v->recovery_bytes)return false;
    uint8_t digest[32];struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,image,bytes);ln_sha256_finish(&h,digest);
    if(!equal(digest,v->recovery_sha256))return false;
    const struct ln_image_policy policy={.target=1285,.allowed_profiles=1,.ram_start=0x08000000u,.ram_size=0x00100000u};
    struct ln_image_info next;
    if(ln_image_validate(image,bytes,&policy,&next)!=LINNET_IMAGE_OK||
       next.load_address!=0x08000000u||next.entry_address!=v->entry_address||
       !equal(next.build_id,v->recovery_build))return false;
    *info=next;return true;
}
