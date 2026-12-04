/* Original Linnet serialization. No NAND I/O, allocation, root selection or
 * maintenance admission is implied by a valid record. Boot state is the shared
 * target-independent contract rather than a second rollback implementation. */
#include "journal_root.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(uintptr_t p,unsigned n){return p&&p<=UINTPTR_MAX-n;}
static bool disjoint(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(x,an)&&span(y,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static bool zero(const uint8_t *p,unsigned n){for(unsigned i=0;i<n;i++)if(p[i])return false;return true;}
static bool erased(const uint8_t *p,unsigned n){for(unsigned i=0;i<n;i++)if(p[i]!=255u)return false;return true;}
static bool valid(const struct ln_n58_journal_root *r){
    if(!r||!r->generation||r->generation==UINT64_MAX||(r->flags&~1u)||
       !r->membership_generation||r->membership_generation==UINT32_MAX||
       r->phase>LN_N58_JOURNAL_ROOT_INTENT||
       (r->phase==LN_N58_JOURNAL_ROOT_STABLE?
         (r->victim!=LN_N58_JOURNAL_ROOT_NO_MEMBER||r->erase_incarnation):
         (r->generation==1u||r->victim>=3u||!r->erase_incarnation||r->erase_incarnation==UINT32_MAX))||
       r->apple_bytes<1552u||r->apple_bytes>0x25200u||
       r->bootstrap_bytes<1540u||r->bootstrap_bytes>0x25200u||
       (r->physical_blocks!=4096u&&r->physical_blocks!=8192u)||
       (r->physical_bytes!=4224u&&r->physical_bytes!=4314u)||
       r->usable<=23u||r->usable>r->physical_blocks||!r->control_usn||!r->data_sequence)return false;
    unsigned roles[4]={r->primary_bank,r->anchor_bank[0],r->anchor_bank[1],r->anchor_bank[2]};
    if(r->primary_bank!=0||!r->apple_bank||r->apple_bank>=4u)return false;
    for(unsigned n=0;n<4;n++){
        if(roles[n]>=4u)return false;
        for(unsigned m=0;m<n;m++)if(roles[n]==roles[m])return false;
        if((r->parity[n]!=13u&&r->parity[n]!=26u)||
           10u+8u*(512u+r->parity[n])>r->physical_bytes||
           zero(r->chip_id[n],12)||erased(r->chip_id[n],12)||
           (n&&!equal(r->chip_id[0],r->chip_id[n],12)))return false;
        if(zero(r->vfl_sha256[n],32)||zero(r->factory_sha256[n],32))return false;
    }
    for(unsigned n=0;n<3;n++){
        if(!r->controls[n]||r->controls[n]>=r->usable)return false;
        for(unsigned m=0;m<n;m++)if(r->controls[n]==r->controls[m])return false;
    }
    /* Four chip enables times128 physical pages, in4096-byte FTL pages.
     * This count has no relationship to the512-byte public block I/O unit. */
    uint32_t pages=(r->usable-23u)*(4u*128u);
    if(!r->media_first_page||r->media_first_page>=pages||!r->media_pages||
       r->media_pages>pages-r->media_first_page)return false;
    bool open=(r->flags&LN_N58_JOURNAL_ROOT_OPEN)!=0;
    if(open?(!r->mount_generation||r->mount_generation>r->generation||zero(r->mount_nonce,32)):
            (r->mount_generation||!zero(r->mount_nonce,32)))return false;
    if((r->generation==1u)!=zero(r->previous_sha256,32)||zero(r->apple_sha256,32)||
       zero(r->bootstrap_sha256,32)||zero(r->context_sha256,32)||
       zero(r->operation_id,32)||zero(r->installation_id,32)||zero(r->semantic_id,32)||
       (r->generation==1u&&!equal(r->operation_id,r->semantic_id,32))||
       (r->phase==LN_N58_JOURNAL_ROOT_INTENT&&equal(r->operation_id,r->semantic_id,32)))return false;
    uint8_t state[LINNET_BOOT_STATE_SIZE];
    if(!ln_boot_state_encode(&r->boot,state,sizeof state))return false;
    unsigned slots=0;
    for(unsigned n=0;n<2;n++){
        if(!r->slot_bytes[n]){
            if(!zero(r->slot_build[n],32)||!zero(r->slot_sha256[n],32))return false;
        }else{
            if(r->slot_bytes[n]<LINNET_IMAGE_HEADER_SIZE+4u||r->slot_bytes[n]>0x00400000u||
               zero(r->slot_build[n],32)||zero(r->slot_sha256[n],32))return false;
            slots|=1u<<n;
        }
    }
    return (r->boot.confirmed_slot==LINNET_BOOT_NO_SLOT||(slots&(1u<<r->boot.confirmed_slot)))&&
        (r->boot.candidate_slot==LINNET_BOOT_NO_SLOT||(slots&(1u<<r->boot.candidate_slot)));
}
/* Maintenance identity can change without changing semantic state. The three
 * full roots still carry the entire authoritative shared Boot state. */
static void semantic_hash(const uint8_t *data,uint8_t digest[32]){
    static const uint8_t domain[]={'L','N','N','4','S','E','M','3'};
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,domain,sizeof domain);
    ln_sha256_update(&hash,data+20,8);ln_sha256_update(&hash,data+32,336);
    ln_sha256_update(&hash,data+400,320);ln_sha256_update(&hash,data+724,16);
    ln_sha256_update(&hash,data+788,32);ln_sha256_update(&hash,data+852,32);
    ln_sha256_finish(&hash,digest);
}
bool ln_n58_journal_root_same_membership(const struct ln_n58_journal_root *a,const struct ln_n58_journal_root *b){
    if(!span((uintptr_t)a,sizeof(*a))||!span((uintptr_t)b,sizeof(*b))||
       (((uintptr_t)a|(uintptr_t)b)&7u)||!valid(a)||!valid(b))return false;
    if(a->membership_generation!=b->membership_generation||a->primary_bank!=b->primary_bank||
       a->apple_bank!=b->apple_bank||a->apple_bytes!=b->apple_bytes||a->bootstrap_bytes!=b->bootstrap_bytes||
       a->physical_blocks!=b->physical_blocks||a->physical_bytes!=b->physical_bytes||a->usable!=b->usable||
       a->media_first_page!=b->media_first_page||a->media_pages!=b->media_pages)return false;
    for(unsigned n=0;n<3;n++)if(a->anchor_bank[n]!=b->anchor_bank[n])return false;
    return equal(a->installation_id,b->installation_id,32)&&equal(a->apple_sha256,b->apple_sha256,32)&&
        equal(a->bootstrap_sha256,b->bootstrap_sha256,32)&&equal(a->parity,b->parity,4)&&
        equal((const uint8_t *)a->chip_id,(const uint8_t *)b->chip_id,48)&&
        equal((const uint8_t *)a->factory_sha256,(const uint8_t *)b->factory_sha256,128);
}
bool ln_n58_journal_root_encode(const struct ln_n58_journal_root *r,uint8_t *out){
    if(!disjoint(r,sizeof(*r),out,4096)||((uintptr_t)r&7u)||!valid(r))return false;
    for(unsigned n=0;n<4096;n++)out[n]=255;
    static const uint8_t magic[]={'L','N','N','4','J','R','T','3'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={3,1024,(uint32_t)r->generation,r->flags,(uint32_t)r->mount_generation,4,
        r->physical_blocks,r->physical_bytes,r->usable,r->media_first_page,r->media_pages,
        r->control_usn,r->data_sequence,r->primary_bank,r->apple_bank,r->anchor_bank[0],r->anchor_bank[1]};
    for(unsigned n=0;n<17;n++)ln_write_le32(out+8+4*n,words[n]);
    for(unsigned n=0;n<3;n++){out[76+2*n]=(uint8_t)r->controls[n];out[77+2*n]=(uint8_t)(r->controls[n]>>8);}
    for(unsigned n=0;n<4;n++)out[84+n]=r->parity[n];
    for(unsigned n=0;n<48;n++)out[88+n]=((const uint8_t *)r->chip_id)[n];
    (void)ln_boot_state_encode(&r->boot,out+136,LINNET_BOOT_STATE_SIZE);
    for(unsigned n=0;n<2;n++)ln_write_le32(out+168+4*n,r->slot_bytes[n]);
    const uint8_t *arrays[]={(const uint8_t *)r->slot_build,(const uint8_t *)r->slot_sha256,
        r->apple_sha256,r->bootstrap_sha256,r->previous_sha256,r->mount_nonce,r->context_sha256,
        (const uint8_t *)r->vfl_sha256,(const uint8_t *)r->factory_sha256};
    const unsigned offsets[]={176,240,304,336,368,400,432,464,592},sizes[]={64,64,32,32,32,32,32,128,128};
    for(unsigned a=0;a<9;a++)for(unsigned n=0;n<sizes[a];n++)out[offsets[a]+n]=arrays[a][n];
    const uint32_t more[]={(uint32_t)(r->generation>>32),(uint32_t)(r->mount_generation>>32),
        r->anchor_bank[2],r->apple_bytes,r->bootstrap_bytes,r->membership_generation,
        r->phase,r->victim,r->erase_incarnation};
    for(unsigned n=0;n<9;n++)ln_write_le32(out+720+4*n,more[n]);
    for(unsigned n=0;n<32;n++){out[756+n]=r->operation_id[n];out[788+n]=r->installation_id[n];out[852+n]=r->semantic_id[n];}
    semantic_hash(out,out+820);ln_write_le32(out+1020,ln_crc32(out,1020));return true;
}
bool ln_n58_journal_root_decode(const uint8_t *data,struct ln_n58_journal_root *r){
    if(!disjoint(data,4096,r,sizeof(*r))||((uintptr_t)r&7u))return false;
    *r=(struct ln_n58_journal_root){0};
    static const uint8_t magic[]={'L','N','N','4','J','R','T','3'};
    if(!equal(data,magic,8)||ln_read_le32(data+8)!=3u||ln_read_le32(data+12)!=1024u||
       ln_read_le32(data+28)!=4u||!erased(data+82,2)||!erased(data+884,136)||!erased(data+1024,3072)||
       ln_crc32(data,1020)!=ln_read_le32(data+1020))return false;
    uint8_t digest[32];semantic_hash(data,digest);if(!equal(digest,data+820,32))return false;
    struct ln_n58_journal_root next={.generation=ln_read_le32(data+16)|((uint64_t)ln_read_le32(data+720)<<32),.flags=ln_read_le32(data+20),
        .mount_generation=ln_read_le32(data+24)|((uint64_t)ln_read_le32(data+724)<<32),.physical_blocks=ln_read_le32(data+32),
        .physical_bytes=ln_read_le32(data+36),.usable=ln_read_le32(data+40),
        .media_first_page=ln_read_le32(data+44),.media_pages=ln_read_le32(data+48),
        .control_usn=ln_read_le32(data+52),.data_sequence=ln_read_le32(data+56),
        .primary_bank=ln_read_le32(data+60),.apple_bank=ln_read_le32(data+64),
        .anchor_bank={ln_read_le32(data+68),ln_read_le32(data+72),ln_read_le32(data+728)},
        .apple_bytes=ln_read_le32(data+732),.bootstrap_bytes=ln_read_le32(data+736),
        .membership_generation=ln_read_le32(data+740),.phase=ln_read_le32(data+744),
        .victim=ln_read_le32(data+748),.erase_incarnation=ln_read_le32(data+752)};
    for(unsigned n=0;n<32;n++){next.operation_id[n]=data[756+n];next.installation_id[n]=data[788+n];next.semantic_id[n]=data[852+n];}
    for(unsigned n=0;n<3;n++)next.controls[n]=(uint16_t)(data[76+2*n]|((uint16_t)data[77+2*n]<<8));
    for(unsigned n=0;n<4;n++)next.parity[n]=data[84+n];
    for(unsigned n=0;n<48;n++)((uint8_t *)next.chip_id)[n]=data[88+n];
    if(!ln_boot_state_decode(&next.boot,data+136,LINNET_BOOT_STATE_SIZE))return false;
    for(unsigned n=0;n<2;n++)next.slot_bytes[n]=ln_read_le32(data+168+4*n);
    uint8_t *arrays[]={(uint8_t *)next.slot_build,(uint8_t *)next.slot_sha256,next.apple_sha256,
        next.bootstrap_sha256,next.previous_sha256,next.mount_nonce,next.context_sha256,
        (uint8_t *)next.vfl_sha256,(uint8_t *)next.factory_sha256};
    const unsigned offsets[]={176,240,304,336,368,400,432,464,592},sizes[]={64,64,32,32,32,32,32,128,128};
    for(unsigned a=0;a<9;a++)for(unsigned n=0;n<sizes[a];n++)arrays[a][n]=data[offsets[a]+n];
    if(!valid(&next))return false;
    *r=next;return true;
}
