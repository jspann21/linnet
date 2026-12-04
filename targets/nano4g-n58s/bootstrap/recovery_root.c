/* Original v4 root extension. Serialization/validation only, never admission. */
#include "recovery_root.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool all(const uint8_t *p,unsigned n,unsigned value){for(unsigned i=0;i<n;i++)if(p[i]!=value)return false;return true;}
static bool identity(const uint8_t *p){return !all(p,32,0)&&!all(p,32,255);}
static bool extension_valid(const struct ln_n58_recovery_root *r){
    if(r->wal_abi!=1u||r->pin_policy!=1u||r->recovery_bytes<132u||r->recovery_bytes>0x00100080u||
       !identity(r->recovery_build)||!identity(r->recovery_sha256))return false;
    if(r->native_ownership){
        if((r->usb_logical_bytes!=512u&&r->usb_logical_bytes!=4096u)||
           r->native_ownership>LN_N58_RECOVERY_NATIVE_DRAIN||
           ((r->state.flags&LN_N58_JOURNAL_ROOT_OPEN)?
                r->native_ownership<LN_N58_RECOVERY_NATIVE_INITIAL:
                r->native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED))return false;
    }else if(r->usb_logical_bytes)return false;
    if(r->state.flags&LN_N58_JOURNAL_ROOT_OPEN){
        return r->map_schema==1u&&ln_n58_recovery_reference_valid(&r->map)&&
            r->recovery_bytes<=((r->map.bytes-132u)/12u)*4096u;
    }
    return !r->map_schema&&!r->map.bytes&&!r->map.fragments&&all(r->map.sha256,32,0);
}
/* The v3 projection deliberately has its own original domain/hash. It only
 * reuses the already checked base encoding. Every new v4 field joins SEM4. */
static void semantic(const uint8_t *data,bool v4,uint8_t digest[32]){
    const uint8_t domain[]={'L','N','N','4','S','E','M',v4?'4':'3'};
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,sizeof domain);
    ln_sha256_update(&h,data+20,8);ln_sha256_update(&h,data+32,336);
    ln_sha256_update(&h,data+400,320);ln_sha256_update(&h,data+724,16);
    ln_sha256_update(&h,data+788,32);ln_sha256_update(&h,data+852,v4?152u:32u);
    /* Preserve old candidate identities; OWN1 adds all three extension words
     * to SEM4. Unknown extensions are rejected before semantic validation. */
    if(v4&&ln_read_le32(data+1004)==0x314e574fu)ln_sha256_update(&h,data+1004,12);
    ln_sha256_finish(&h,digest);
}
static void hash(const uint8_t *data,uint8_t digest[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,data,4096);ln_sha256_finish(&h,digest);
}
bool ln_n58_recovery_root_encode(const struct ln_n58_recovery_root *r,uint8_t *out,uint8_t *scratch){
    if(!separate(r,sizeof(*r),out,4096)||!separate(r,sizeof(*r),scratch,4096)||
       !separate(out,4096,scratch,4096)||((uintptr_t)r&7u)||!extension_valid(r)||
       !ln_n58_journal_root_encode(&r->state,scratch))return false;
    scratch[7]='4';ln_write_le32(scratch+8,4);
    const uint32_t words[]={r->map_schema,r->map.bytes,r->map.fragments,r->wal_abi,r->pin_policy};
    for(unsigned n=0;n<5;n++)ln_write_le32(scratch+884u+4u*n,words[n]);
    for(unsigned n=0;n<32;n++)scratch[904+n]=r->map.sha256[n];
    ln_write_le32(scratch+936,r->recovery_bytes);
    for(unsigned n=0;n<32;n++){scratch[940+n]=r->recovery_build[n];scratch[972+n]=r->recovery_sha256[n];}
    if(r->native_ownership){
        ln_write_le32(scratch+1004,0x314e574fu); /* OWN1 */
        ln_write_le32(scratch+1008,r->native_ownership);ln_write_le32(scratch+1012,r->usb_logical_bytes);
    }
    semantic(scratch,true,scratch+820);ln_write_le32(scratch+1020,ln_crc32(scratch,1020));
    for(unsigned n=0;n<4096;n++)out[n]=scratch[n];return true;
}
/* Internal frame decoding may project its already-hashed candidate in place.
 * All original extension fields are saved before projection. Public decode
 * requires disjoint immutable input and scratch. */
static bool decode_fields(const uint8_t *data,struct ln_n58_recovery_root *r,uint8_t *scratch){
    const uint8_t magic[]={'L','N','N','4','J','R','T','4'};
    if(!equal(data,magic,8)||ln_read_le32(data+8)!=4u||ln_read_le32(data+12)!=1024u||
       !(all(data+1004,16,255)||(ln_read_le32(data+1004)==0x314e574fu&&
           ln_read_le32(data+1008)>=LN_N58_RECOVERY_NATIVE_CLOSED&&
           ln_read_le32(data+1008)<=LN_N58_RECOVERY_NATIVE_DRAIN&&all(data+1016,4,255)))||
       ln_read_le32(data+1020)!=ln_crc32(data,1020))return false;
    uint8_t digest[32];semantic(data,true,digest);if(!equal(digest,data+820,32))return false;
    struct ln_n58_recovery_root next={.map_schema=ln_read_le32(data+884),
        .map={.bytes=ln_read_le32(data+888),.fragments=ln_read_le32(data+892)},
        .wal_abi=ln_read_le32(data+896),.pin_policy=ln_read_le32(data+900),.recovery_bytes=ln_read_le32(data+936)};
    if(ln_read_le32(data+1004)==0x314e574fu){
        next.native_ownership=ln_read_le32(data+1008);next.usb_logical_bytes=ln_read_le32(data+1012);
    }
    for(unsigned n=0;n<32;n++){next.map.sha256[n]=data[904+n];next.recovery_build[n]=data[940+n];next.recovery_sha256[n]=data[972+n];}
    for(unsigned n=0;n<4096;n++)scratch[n]=data[n];
    scratch[7]='3';ln_write_le32(scratch+8,3);
    for(unsigned n=884;n<1020;n++)scratch[n]=255;
    semantic(scratch,false,scratch+820);ln_write_le32(scratch+1020,ln_crc32(scratch,1020));
    if(!ln_n58_journal_root_decode(scratch,&next.state)||!extension_valid(&next))return false;
    *r=next;return true;
}
bool ln_n58_recovery_root_decode(const uint8_t *data,struct ln_n58_recovery_root *r,uint8_t *scratch){
    if(!separate(data,4096,r,sizeof(*r))||!separate(data,4096,scratch,4096)||
       !separate(r,sizeof(*r),scratch,4096)||((uintptr_t)r&7u))return false;
    return decode_fields(data,r,scratch);
}
bool ln_n58_recovery_root_same_membership(const struct ln_n58_recovery_root *a,
    const struct ln_n58_recovery_root *b){
    if(!span(a,sizeof(*a))||!span(b,sizeof(*b))||(((uintptr_t)a|(uintptr_t)b)&7u)||
       !extension_valid(a)||!extension_valid(b))return false;
    return ln_n58_journal_root_same_membership(&a->state,&b->state)&&a->wal_abi==b->wal_abi&&
        a->pin_policy==b->pin_policy&&a->recovery_bytes==b->recovery_bytes&&
        (a->native_ownership!=0)==(b->native_ownership!=0)&&a->usb_logical_bytes==b->usb_logical_bytes&&
        equal(a->recovery_build,b->recovery_build,32)&&equal(a->recovery_sha256,b->recovery_sha256,32);
}
bool ln_n58_recovery_root_frame_encode(const uint8_t *root,unsigned member,uint8_t *frame,uint8_t *scratch){
    if(member>=3u||!separate(root,4096,frame,1536)||!separate(root,4096,scratch,4096)||
       !separate(frame,1536,scratch,4096))return false;
    struct ln_n58_recovery_root decoded;
    if(!ln_n58_recovery_root_decode(root,&decoded,scratch))return false;
    const uint8_t magic[]={'L','N','N','4','J','P','G','4'};
    for(unsigned n=0;n<1536;n++)frame[n]=255;
    for(unsigned n=0;n<8;n++)frame[n]=magic[n];
    ln_write_le32(frame+8,4);ln_write_le32(frame+12,1536);ln_write_le32(frame+16,member);
    ln_write_le32(frame+20,1024);ln_write_le64(frame+24,decoded.state.generation);hash(root,frame+32);
    for(unsigned n=0;n<1024;n++)frame[64+n]=root[n];
    ln_write_le32(frame+1532,ln_crc32(frame,1532));return true;
}
static bool frame_record(const uint8_t *frame,unsigned member,struct ln_n58_recovery_root *root,uint8_t *scratch){
    const uint8_t magic[]={'L','N','N','4','J','P','G','4'};
    if(!equal(frame,magic,8)||ln_read_le32(frame+8)!=4u||ln_read_le32(frame+12)!=1536u||
       ln_read_le32(frame+16)!=member||ln_read_le32(frame+20)!=1024u||
       !all(frame+1088,444,255)||ln_read_le32(frame+1532)!=ln_crc32(frame,1532))return false;
    /* The immutable frame retains the full header while its already-hashed
     * scratch candidate is projected in place. No caller output is a scratch. */
    for(unsigned n=0;n<1024;n++)scratch[n]=frame[64+n];
    for(unsigned n=1024;n<4096;n++)scratch[n]=255;
    uint8_t digest[32];hash(scratch,digest);if(!equal(digest,frame+32,32))return false;
    struct ln_n58_recovery_root decoded;
    if(!decode_fields(scratch,&decoded,scratch)||
       decoded.state.generation!=ln_read_le64(frame+24))return false;
    *root=decoded;return true;
}
bool ln_n58_recovery_root_frame_record(const uint8_t *frame,unsigned member,
    struct ln_n58_recovery_root *root,uint8_t *scratch){
    if(member>=3u||!separate(frame,1536,root,sizeof(*root))||!separate(frame,1536,scratch,4096)||
       !separate(root,sizeof(*root),scratch,4096)||((uintptr_t)root&7u))return false;
    return frame_record(frame,member,root,scratch);
}
bool ln_n58_recovery_root_frame_decode(const uint8_t *frame,unsigned member,uint8_t *root,uint8_t *scratch){
    if(member>=3u||!separate(frame,1536,root,4096)||!separate(frame,1536,scratch,4096)||
       !separate(root,4096,scratch,4096))return false;
    struct ln_n58_recovery_root decoded;
    if(!frame_record(frame,member,&decoded,scratch))return false;
    for(unsigned n=0;n<1024;n++)root[n]=frame[64+n];
    for(unsigned n=1024;n<4096;n++)root[n]=255;
    return true;
}
