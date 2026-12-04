#include "initial_witness.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/sha256.h"
_Static_assert(sizeof(struct ln_n58_initial_witness)==512,"Initial intent body layout changed");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool filled(const uint8_t *p,unsigned n,uint8_t value){for(unsigned k=0;k<n;k++)if(p[k]!=value)return false;return true;}
static bool identity(const uint8_t *p){return !filled(p,32,0)&&!filled(p,32,255);}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,p,n);ln_sha256_finish(&hash,out);
}
bool ln_n58_initial_witness_valid(const struct ln_n58_initial_witness *s){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||
       (s->mode!=LN_N58_INITIAL_WITNESS_APPEND&&s->mode!=LN_N58_INITIAL_WITNESS_RECLAIM)||
       (s->blocks!=4096u&&s->blocks!=8192u)||(s->physical_bytes!=4224u&&s->physical_bytes!=4314u)||
       s->pages_per_block!=128u||(s->parity_bytes!=13u&&s->parity_bytes!=26u)||
       10u+8u*(512u+s->parity_bytes)>s->physical_bytes||s->ce>=4u||
       !s->virtual_block||s->virtual_block>=s->blocks||s->old_physical!=s->virtual_block||
       s->logical_block>=s->blocks||!s->closing_sequence||s->closing_sequence==UINT32_MAX||
       !s->spare_physical||s->spare_physical>=s->blocks||s->spare_physical==s->old_physical||
       s->spare_slot>=820u||s->old_context_row<128u||s->old_context_row>=s->blocks*128u||
       s->next_context_row<128u||s->next_context_row>=s->blocks*128u||
       ((s->old_context_row|s->next_context_row)&7u)||s->old_context_row==s->next_context_row||
       s->retained_seed_row<128u||s->retained_seed_row>=200u*128u||(s->retained_seed_row&127u)||
       s->apple_prefix_rows<2u||s->apple_prefix_rows>126u)return false;
    unsigned old=s->old_context_row/128u,next=s->next_context_row/128u,seed=s->retained_seed_row/128u;
    if(s->spare_physical<=s->spare_slot)return false;
    unsigned pool=s->spare_physical-s->spare_slot;
    if(pool<=23u||s->blocks-pool>820u||s->virtual_block>=pool||old>=pool||next>=pool||seed>=pool||
       s->logical_block>=pool-23u)return false;
    if(s->old_physical==old||s->old_physical==next||s->old_physical==seed||
       s->spare_physical==old||s->spare_physical==next||s->spare_physical==seed)return false;
    if(s->mode==LN_N58_INITIAL_WITNESS_APPEND){
        if(s->next_context_row!=s->old_context_row+8u||next!=old)return false;
    }else if(old==next||seed==next||(s->next_context_row&127u))return false;
    for(unsigned n=0;n<LN_N58_WITNESS_BINDINGS;n++)if(!identity(s->binding[n]))return false;
    return true;
}
static void body_encode(const struct ln_n58_initial_witness *s,uint8_t *out){
    const uint32_t words[]={s->mode,s->blocks,s->physical_bytes,s->pages_per_block,s->parity_bytes,s->ce,
        s->virtual_block,s->old_physical,s->logical_block,s->closing_sequence,s->spare_physical,
        s->old_context_row,s->next_context_row,s->spare_slot,s->retained_seed_row,s->apple_prefix_rows};
    for(unsigned n=0;n<16;n++)ln_write_le32(out+4u*n,words[n]);
    for(unsigned n=0;n<448;n++)out[64+n]=((const uint8_t *)s->binding)[n];
}
static void body_decode(const uint8_t *p,struct ln_n58_initial_witness *s){
    *s=(struct ln_n58_initial_witness){
        .mode=ln_read_le32(p),.blocks=ln_read_le32(p+4),.physical_bytes=ln_read_le32(p+8),
        .pages_per_block=ln_read_le32(p+12),.parity_bytes=ln_read_le32(p+16),.ce=ln_read_le32(p+20),
        .virtual_block=ln_read_le32(p+24),.old_physical=ln_read_le32(p+28),.logical_block=ln_read_le32(p+32),
        .closing_sequence=ln_read_le32(p+36),.spare_physical=ln_read_le32(p+40),.old_context_row=ln_read_le32(p+44),
        .next_context_row=ln_read_le32(p+48),.spare_slot=ln_read_le32(p+52),.retained_seed_row=ln_read_le32(p+56),
        .apple_prefix_rows=ln_read_le32(p+60)};
    for(unsigned n=0;n<448;n++)((uint8_t *)s->binding)[n]=p[64+n];
}
static const uint8_t magic[8]={'L','N','N','4','W','I','T','1'};
bool ln_n58_initial_witness_encode(const struct ln_n58_initial_witness *s,unsigned member,uint8_t *out){
    if(member>=2u||!separate(s,sizeof(*s),out,1536)||!ln_n58_initial_witness_valid(s))return false;
    for(unsigned n=0;n<1536;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={1,1536,member,512,2,0};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4u*n,words[n]);
    body_encode(s,out+64);digest(out+64,512,out+32);ln_write_le32(out+1532,ln_crc32(out,1532));return true;
}
bool ln_n58_initial_witness_decode(const uint8_t *frame,unsigned member,struct ln_n58_initial_witness *s){
    if(member>=2u||!separate(frame,1536,s,sizeof(*s))||((uintptr_t)s&3u)||
       !ln_bytes_equal(frame,magic,8)||ln_read_le32(frame+8)!=1u||ln_read_le32(frame+12)!=1536u||
       ln_read_le32(frame+16)!=member||ln_read_le32(frame+20)!=512u||
       ln_read_le32(frame+24)!=2u||ln_read_le32(frame+28)||!filled(frame+576,956,255)||
       ln_read_le32(frame+1532)!=ln_crc32(frame,1532))return false;
    uint8_t hash[32];digest(frame+64,512,hash);if(!ln_bytes_equal(hash,frame+32,32))return false;
    struct ln_n58_initial_witness next;body_decode(frame+64,&next);
    if(!ln_n58_initial_witness_valid(&next))return false;
    *s=next;return true;
}
