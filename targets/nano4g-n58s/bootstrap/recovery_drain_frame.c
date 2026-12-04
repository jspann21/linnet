#include "recovery_drain_frame.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static const uint8_t magic[]={'L','N','N','4','D','P','F','1'};
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool identity(const uint8_t *p){
    unsigned zero=0,erased=0;
    for(unsigned n=0;n<32;n++){zero|=p[n];erased|=p[n]^255u;}
    return zero&&erased;
}
bool ln_n58_drain_reference_valid(const struct ln_n58_drain_reference *r){
    return span(r,sizeof(*r))&&!((uintptr_t)r&3u)&&r->bytes>=516u&&
        r->bytes<=LN_N58_PLAN_STORED_MAX&&r->fragments==(r->bytes+1403u)/1404u&&
        identity(r->sha256)&&identity(r->installation_id)&&identity(r->mount_nonce);
}
bool ln_n58_drain_frame_encode(const struct ln_n58_drain_reference *r,
    const uint8_t *plan,unsigned member,unsigned index,uint8_t *out){
    if(!ln_n58_drain_reference_valid(r)||member>=3u||index>=r->fragments||
       !separate(r,sizeof(*r),plan,r->bytes)||!separate(r,sizeof(*r),out,1536)||
       !separate(plan,r->bytes,out,1536))return false;
    struct ln_sha256 h;uint8_t digest[32];
    ln_sha256_init(&h);ln_sha256_update(&h,plan,r->bytes);ln_sha256_finish(&h,digest);
    if(!equal(digest,r->sha256,32))return false;
    for(unsigned n=0;n<1536;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={1,1536,member,index,r->fragments,r->bytes};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4u*n,words[n]);
    for(unsigned n=0;n<32;n++){
        out[32+n]=r->sha256[n];out[64+n]=r->installation_id[n];out[96+n]=r->mount_nonce[n];
    }
    unsigned offset=index*1404u,count=r->bytes-offset;if(count>1404u)count=1404u;
    for(unsigned n=0;n<count;n++)out[128+n]=plan[offset+n];
    ln_write_le32(out+1532,ln_crc32(out,1532));return true;
}
bool ln_n58_drain_frame_decode(const struct ln_n58_drain_reference *r,
    const uint8_t *frame,unsigned member,unsigned index,uint8_t *out,unsigned *copied){
    const void *p[]={r,frame,out,copied};const unsigned bytes[]={sizeof(*r),1536,1404,sizeof(*copied)};
    if(!ln_n58_drain_reference_valid(r)||member>=3u||index>=r->fragments||((uintptr_t)copied&3u))return false;
    for(unsigned n=0;n<4;n++){
        if(!span(p[n],bytes[n]))return false;
        for(unsigned j=0;j<n;j++)if(!separate(p[n],bytes[n],p[j],bytes[j]))return false;
    }
    if(!equal(frame,magic,8)||ln_read_le32(frame+8)!=1u||ln_read_le32(frame+12)!=1536u||
       ln_read_le32(frame+16)!=member||ln_read_le32(frame+20)!=index||
       ln_read_le32(frame+24)!=r->fragments||ln_read_le32(frame+28)!=r->bytes||
       !equal(frame+32,r->sha256,32)||!equal(frame+64,r->installation_id,32)||
       !equal(frame+96,r->mount_nonce,32)||ln_read_le32(frame+1532)!=ln_crc32(frame,1532))return false;
    unsigned count=r->bytes-index*1404u;if(count>1404u)count=1404u;
    for(unsigned n=128u+count;n<1532u;n++)if(frame[n]!=255u)return false;
    for(unsigned n=0;n<1404;n++)out[n]=n<count?frame[128+n]:255u;
    *copied=count;return true;
}
