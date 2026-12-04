/* Original canonical recovery map. No filesystem, controller or pin authority. */
#include "recovery_map.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
_Static_assert(sizeof(struct ln_n58_recovery_slice)==12,"Recovery slice RAM layout changed");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool identity(const uint8_t *p){
    unsigned any=0,different=0;for(unsigned n=0;n<32;n++){any|=p[n];different|=p[n]^255u;}
    return any&&different;
}
static bool policy_valid(const struct ln_n58_recovery_policy *p){
    return span(p,sizeof(*p))&&!((uintptr_t)p&3u)&&(p->banks==2u||p->banks==4u)&&
        (p->blocks==4096u||p->blocks==8192u)&&p->image_bytes>=132u&&p->image_bytes<=0x00400000u&&
        p->wal_abi==1u&&identity(p->installation_id)&&identity(p->mount_nonce)&&identity(p->image_sha256);
}
bool ln_n58_recovery_policy_valid(const struct ln_n58_recovery_policy *p){return policy_valid(p);}
bool ln_n58_recovery_reference_valid(const struct ln_n58_recovery_reference *r){
    return span(r,sizeof(*r))&&!((uintptr_t)r&3u)&&r->bytes>=144u&&r->bytes<=LN_N58_RECOVERY_MAP_MAX&&
        !((r->bytes-132u)%12u)&&r->fragments==(r->bytes+1403u)/1404u&&identity(r->sha256);
}
static void hash(const uint8_t *p,unsigned bytes,uint8_t digest[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,digest);
}
static const uint8_t map_magic[]={'L','N','N','4','R','M','P','1'};
static const uint8_t frame_magic[]={'L','N','N','4','R','M','F','1'};
unsigned ln_n58_recovery_map_bytes(unsigned entries){
    return entries&&entries<=LN_N58_RECOVERY_MAP_ENTRIES?132u+12u*entries:0;
}
static unsigned header(const uint8_t *data,unsigned bytes){
    if(!span(data,bytes)||bytes<144u||bytes>LN_N58_RECOVERY_MAP_MAX||
       !equal(data,map_magic,8)||ln_read_le32(data+8)!=1u||ln_read_le32(data+12)!=128u||
       ln_read_le32(data+16)!=bytes)return 0;
    unsigned entries=ln_read_le32(data+24);
    return ln_n58_recovery_map_bytes(entries)==bytes?entries:0;
}
static void get(const uint8_t *p,struct ln_n58_recovery_slice *s){
    s->row=ln_read_le32(p);s->offset=ln_read_le16(p+4);s->bytes=ln_read_le16(p+6);
    s->ce=p[8];for(unsigned n=0;n<3;n++)s->reserved[n]=p[9+n];
}
static bool slice_valid(const struct ln_n58_recovery_policy *p,const struct ln_n58_recovery_slice *s){
    return s->ce<p->banks&&s->row>=128u&&s->row<p->blocks*128u&&s->offset<4096u&&
        s->bytes&&s->bytes<=4096u-s->offset&&ln_bytes_zero(s->reserved,3);
}
static bool overlap(const struct ln_n58_recovery_slice *a,const struct ln_n58_recovery_slice *b){
    return a->ce==b->ce&&a->row==b->row&&a->offset<b->offset+b->bytes&&b->offset<a->offset+a->bytes;
}
static bool wire_valid(const struct ln_n58_recovery_policy *p,const uint8_t *data,unsigned bytes){
    if(!policy_valid(p)||!separate(p,sizeof(*p),data,bytes))return false;
    unsigned entries=header(data,bytes);
    if(!entries||ln_read_le32(data+20)!=p->image_bytes||ln_read_le32(data+28)!=p->wal_abi||
       !equal(data+32,p->installation_id,32)||!equal(data+64,p->mount_nonce,32)||
       !equal(data+96,p->image_sha256,32)||ln_read_le32(data+bytes-4u)!=ln_crc32(data,bytes-4u))return false;
    unsigned remaining=p->image_bytes;
    for(unsigned n=0;n<entries;n++){
        struct ln_n58_recovery_slice current;get(data+128u+12u*n,&current);
        if(!slice_valid(p,&current)||current.bytes>remaining)return false;
        remaining-=current.bytes;
        for(unsigned before=0;before<n;before++){
            struct ln_n58_recovery_slice old;get(data+128u+12u*before,&old);
            if(overlap(&old,&current))return false;
        }
    }
    return !remaining;
}
bool ln_n58_recovery_map_encode(const struct ln_n58_recovery_policy *p,
    const struct ln_n58_recovery_slice *slices,unsigned entries,uint8_t *out,unsigned bytes){
    unsigned needed=ln_n58_recovery_map_bytes(entries);
    if(!needed||needed!=bytes||!policy_valid(p)||((uintptr_t)slices&3u)||
       !separate(p,sizeof(*p),slices,12u*entries)||!separate(p,sizeof(*p),out,bytes)||
       !separate(slices,12u*entries,out,bytes))return false;
    unsigned remaining=p->image_bytes;
    for(unsigned n=0;n<entries;n++){
        if(!slice_valid(p,slices+n)||slices[n].bytes>remaining)return false;
        remaining-=slices[n].bytes;
        for(unsigned before=0;before<n;before++)if(overlap(slices+before,slices+n))return false;
    }
    if(remaining)return false;
    for(unsigned n=0;n<8;n++)out[n]=map_magic[n];
    const uint32_t words[]={1,128,bytes,p->image_bytes,entries,p->wal_abi};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8u+4u*n,words[n]);
    const uint8_t *ids[]={p->installation_id,p->mount_nonce,p->image_sha256};
    for(unsigned i=0;i<3;i++)for(unsigned n=0;n<32;n++)out[32u+32u*i+n]=ids[i][n];
    for(unsigned n=0;n<entries;n++){
        uint8_t *dest=out+128u+12u*n;ln_write_le32(dest,slices[n].row);
        ln_write_le16(dest+4,slices[n].offset);ln_write_le16(dest+6,slices[n].bytes);
        dest[8]=slices[n].ce;for(unsigned i=9;i<12;i++)dest[i]=0;
    }
    ln_write_le32(out+bytes-4u,ln_crc32(out,bytes-4u));return true;
}
bool ln_n58_recovery_map_validate(const struct ln_n58_recovery_policy *p,
    const uint8_t *data,unsigned bytes,const uint8_t *expected){
    if(!separate(p,sizeof(*p),expected,32)||!separate(data,bytes,expected,32)||!identity(expected)||
       !wire_valid(p,data,bytes))return false;
    uint8_t digest[32];hash(data,bytes,digest);return equal(digest,expected,32);
}
bool ln_n58_recovery_map_slice(const uint8_t *data,unsigned bytes,unsigned index,
    struct ln_n58_recovery_slice *out){
    if(!separate(data,bytes,out,sizeof(*out))||((uintptr_t)out&3u))return false;
    unsigned entries=header(data,bytes);if(!entries||index>=entries)return false;
    struct ln_n58_recovery_slice s;get(data+128u+12u*index,&s);
    if(s.ce>=4u||s.row<128u||s.row>=8192u*128u||s.offset>=4096u||!s.bytes||
       s.bytes>4096u-s.offset||!ln_bytes_zero(s.reserved,3))return false;
    *out=s;return true;
}
bool ln_n58_recovery_frame_encode(const struct ln_n58_recovery_policy *p,
    const uint8_t *table,unsigned bytes,unsigned member,unsigned index,uint8_t *out){
    if(member>=3u||!separate(p,sizeof(*p),out,1536)||!separate(table,bytes,out,1536)||
       !wire_valid(p,table,bytes))return false;
    unsigned fragments=(bytes+1403u)/1404u;if(index>=fragments)return false;
    unsigned offset=index*1404u,count=bytes-offset;if(count>1404u)count=1404u;
    for(unsigned n=0;n<1536;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=frame_magic[n];
    const uint32_t words[]={1,1536,member,index,fragments,bytes};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8u+4u*n,words[n]);
    hash(table,bytes,out+32);
    for(unsigned n=0;n<32;n++){out[64+n]=p->installation_id[n];out[96+n]=p->mount_nonce[n];}
    for(unsigned n=0;n<count;n++)out[128+n]=table[offset+n];
    ln_write_le32(out+1532,ln_crc32(out,1532));return true;
}
bool ln_n58_recovery_frame_decode(const struct ln_n58_recovery_policy *p,
    const struct ln_n58_recovery_reference *ref,const uint8_t *frame,unsigned member,
    unsigned index,uint8_t *out,unsigned capacity,unsigned *copied){
    if(!policy_valid(p)||!separate(p,sizeof(*p),ref,sizeof(*ref))||((uintptr_t)ref&3u)||
       !separate(p,sizeof(*p),frame,1536)||!separate(ref,sizeof(*ref),frame,1536)||
       !span(copied,sizeof(*copied))||((uintptr_t)copied&3u)||member>=3u||
       !ln_n58_recovery_reference_valid(ref)||index>=ref->fragments)return false;
    unsigned offset=index*1404u,count=ref->bytes-offset;if(count>1404u)count=1404u;
    if(capacity<count||!span(out,capacity)||!separate(out,capacity,p,sizeof(*p))||
       !separate(out,capacity,ref,sizeof(*ref))||!separate(out,capacity,frame,1536)||
       !separate(out,capacity,copied,sizeof(*copied))||!separate(copied,sizeof(*copied),p,sizeof(*p))||
       !separate(copied,sizeof(*copied),ref,sizeof(*ref))||!separate(copied,sizeof(*copied),frame,1536)||
       !equal(frame,frame_magic,8)||ln_read_le32(frame+8)!=1u||ln_read_le32(frame+12)!=1536u||
       ln_read_le32(frame+16)!=member||ln_read_le32(frame+20)!=index||
       ln_read_le32(frame+24)!=ref->fragments||ln_read_le32(frame+28)!=ref->bytes||
       !equal(frame+32,ref->sha256,32)||!equal(frame+64,p->installation_id,32)||
       !equal(frame+96,p->mount_nonce,32)||ln_read_le32(frame+1532)!=ln_crc32(frame,1532))return false;
    for(unsigned n=128u+count;n<1532u;n++)if(frame[n]!=255u)return false;
    for(unsigned n=0;n<count;n++)out[n]=frame[128+n];
    *copied=count;return true;
}
