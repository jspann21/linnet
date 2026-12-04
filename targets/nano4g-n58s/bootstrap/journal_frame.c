#include "journal_frame.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool disjoint(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static void clear(uint8_t *p,unsigned n){for(unsigned i=0;i<n;i++)p[i]=0;}
static void hash(const uint8_t *p,uint8_t digest[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,4096);ln_sha256_finish(&h,digest);
}
static const uint8_t magic[]={'L','N','N','4','J','P','G','3'};
bool ln_n58_journal_frame_encode(const uint8_t *root,unsigned member,uint8_t *frame){
    if(member>=3u||!disjoint(root,4096,frame,1536))return false;
    struct ln_n58_journal_root decoded;
    if(!ln_n58_journal_root_decode(root,&decoded))return false;
    for(unsigned n=0;n<1536;n++)frame[n]=255;
    for(unsigned n=0;n<8;n++)frame[n]=magic[n];
    ln_write_le32(frame+8,3);ln_write_le32(frame+12,1536);ln_write_le32(frame+16,member);
    ln_write_le32(frame+20,LN_N58_JOURNAL_ROOT_HEADER);
    ln_write_le32(frame+24,(uint32_t)decoded.generation);
    ln_write_le32(frame+28,(uint32_t)(decoded.generation>>32));hash(root,frame+32);
    for(unsigned n=0;n<LN_N58_JOURNAL_ROOT_HEADER;n++)frame[64+n]=root[n];
    ln_write_le32(frame+1532,ln_crc32(frame,1532));return true;
}
bool ln_n58_journal_frame_decode(const uint8_t *frame,unsigned member,uint8_t *root){
    if(member>=3u||!disjoint(frame,1536,root,4096))return false;
    clear(root,4096);
    if(!equal(frame,magic,8)||ln_read_le32(frame+8)!=3u||ln_read_le32(frame+12)!=1536u||
       ln_read_le32(frame+16)!=member||ln_read_le32(frame+20)!=LN_N58_JOURNAL_ROOT_HEADER||
       ln_read_le32(frame+1532)!=ln_crc32(frame,1532))return false;
    for(unsigned n=64+LN_N58_JOURNAL_ROOT_HEADER;n<1532;n++)if(frame[n]!=255u)return false;
    for(unsigned n=0;n<LN_N58_JOURNAL_ROOT_HEADER;n++)root[n]=frame[64+n];
    for(unsigned n=LN_N58_JOURNAL_ROOT_HEADER;n<4096;n++)root[n]=255;
    struct ln_n58_journal_root decoded;uint8_t digest[32];hash(root,digest);
    if(!equal(digest,frame+32,32)||!ln_n58_journal_root_decode(root,&decoded)||
       (uint32_t)decoded.generation!=ln_read_le32(frame+24)||
       (uint32_t)(decoded.generation>>32)!=ln_read_le32(frame+28)){
        clear(root,4096);return false;
    }
    return true;
}
