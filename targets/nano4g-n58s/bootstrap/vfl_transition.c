/* Original Linnet context transformation. Format facts are shared with the
 * read-only mapper; opaque counters/statistics and the second 2 KiB survive.
 * Nothing here issues NAND commands or changes the current admission. */
#include "vfl_transition.h"
#include "boot/include/linnet_boot.h"
#include <stddef.h>
static unsigned u16(const uint8_t *p){return p[0]|((unsigned)p[1]<<8);}
static uint32_t u32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void w16(uint8_t *p,unsigned v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void w32(uint8_t *p,uint32_t v){for(unsigned n=0;n<4;n++)p[n]=(uint8_t)(v>>(8*n));}
static bool span(uintptr_t p,unsigned n){return p&&p<=UINTPTR_MAX-n;}
static bool overlap(uintptr_t a,unsigned an,uintptr_t b,unsigned bn){return a<b+bn&&b<a+an;}
static bool special(const struct ln_n58_factory_bbt *f,unsigned block){
    if(!block)return true;
    for(unsigned n=0;n<f->reserved_count;n++)if(u32(f->header+20+4*n)==block)return true;
    return false;
}
static bool checksums(const uint8_t *p){
    uint32_t sum=0xaabbccdd,xor=0xaabbccdd;
    for(unsigned n=0;n<0x7f8;n+=4){uint32_t v=u32(p+n);sum+=v;xor^=v;}
    return sum==u32(p+0x7f8)&&xor==u32(p+0x7fc);
}
static void finish_checksums(uint8_t *p){
    uint32_t sum=0xaabbccdd,xor=0xaabbccdd;
    for(unsigned n=0;n<0x7f8;n+=4){uint32_t v=u32(p+n);sum+=v;xor^=v;}
    w32(p+0x7f8,sum);w32(p+0x7fc,xor);
}
static bool resolve(const uint8_t *p,unsigned blocks,unsigned block,unsigned *physical){
    unsigned pool=u16(p+0x698),result=block;
    for(unsigned n=0;n<blocks-pool;n++)if(u16(p+0x26+2*n)==block){result=pool+n;break;}
    for(unsigned n=0;n<blocks-pool;n++){
        unsigned value=u16(p+0x26+2*n);
        if(value==result||(value==0xffff&&pool+n==result))return false;
    }
    if(result>=blocks)return false;
    *physical=result;return true;
}
bool ln_n58_vfl_prepare_remap(const uint8_t *data,const uint8_t *metadata,
    const struct ln_n58_factory_bbt *factory,const struct ln_n58_vfl_change *change,
    struct ln_n58_vfl_prepared *out){
    const uintptr_t starts[]={(uintptr_t)data,(uintptr_t)metadata,(uintptr_t)factory,(uintptr_t)change};
    const unsigned sizes[]={4096,10,sizeof(*factory),sizeof(*change)};
    uintptr_t dest=(uintptr_t)out;
    if(!span(dest,sizeof(*out))||(dest&3u))return false;
    for(unsigned n=0;n<4;n++)if(!span(starts[n],sizes[n])||overlap(starts[n],sizes[n],dest,sizeof(*out)))return false;
    if((starts[2]&3u)||(starts[3]&3u))return false;
    *out=(struct ln_n58_vfl_prepared){0};
    unsigned blocks=change->blocks,pool=u16(data+0x698),usable=u16(data+0x696);
    unsigned active=u16(data+0xc),used=u16(data+0xe),ring=change->destination_ring,page=change->destination_page;
    unsigned source=change->virtual_block,slot=change->spare_slot;
    if(!blocks||blocks>8192||!usable||usable>pool||pool>=blocks||blocks-pool>820||
       active>=4||used<8||used>128||(used&7u)||ring>=4||page>120||(page&7u)||
       change->source_row>=blocks*128u||change->source_row/128u!=u16(data+0x68e +2*active)||
       ((change->source_row%128u)&~7u)+8u!=used||
       (ring==active?page!=used:page!=0)||
       !u32(data)||u32(data)==UINT32_MAX||!u32(data+4)||u32(data+4)<=1||
       change->global_counter<u32(data)||change->global_counter==UINT32_MAX||
       change->global_counter-u32(data)>=0x80000000u||
       metadata[8]||metadata[9]!=0x80||u32(metadata)!=u32(data+4)||
       !checksums(data)||u32(data+0x6da)!=0x10001||
       !source||source>=usable||slot>=blocks-pool||slot!=u16(data+0x16)||u16(data+0x26+2*slot)!=0xfff0||
       factory->blocks!=blocks||factory->reserved_count>8||
       ln_n58_factory_bbt_excluded(factory,pool+slot))return false;
    /* All map sources are unique, and a replacement cannot itself be a map
     * source. No remap chaining or unsupported sentinel is manufactured. */
    /* One-way context's allocation cursor is the halfword at 0x16. The
     * seven other way cursors must be inactive. Require a contiguous consumed
     * prefix; gap repair/skipping quarantined slots needs its own transition. */
    for(unsigned n=0x18;n<0x26;n+=2)if(u16(data+n))return false;
    for(unsigned n=0;n<slot;n++)if(u16(data+0x26+2*n)==0xfff0)return false;
    uint8_t sources[1024]={0};
    for(unsigned n=0;n<blocks-pool;n++){
        unsigned value=u16(data+0x26+2*n);
        if(value==0xfff0||value==0xffff)continue;
        if(value>=blocks||(sources[value/8u]&(1u<<(value%8u))))return false;
        sources[value/8u]|=(uint8_t)(1u<<(value%8u));
    }
    for(unsigned n=0;n<blocks-pool;n++){
        unsigned value=u16(data+0x26+2*n),physical=pool+n;
        if(value!=0xfff0&&value!=0xffff&&(sources[physical/8u]&(1u<<(physical%8u))))return false;
    }
    unsigned old;
    if(!resolve(data,blocks,source,&old)||old!=change->failed_physical||
       special(factory,source)||special(factory,old)||(sources[(pool+slot)/8u]&(1u<<((pool+slot)%8u))))return false;
    for(unsigned n=0;n<4;n++){
        unsigned block=u16(data+0x68e +2*n);
        if(!block||block>=usable||special(factory,block)||block==source||block==old||block==pool+slot)return false;
        for(unsigned m=0;m<n;m++)if(u16(data+0x68e +2*m)==block)return false;
    }
    if(ln_n58_factory_bbt_excluded(factory,u16(data+0x68e +2*ring)))return false;
    /* Internal FTL control triplet is excluded in both virtual and resolved
     * physical namespaces. Its relocation requires a separate transaction. */
    for(unsigned current=0;current<2;current++)for(unsigned n=0;n<3;n++){
        unsigned block=current?change->controls[n]:u16(data+0x69a+2*n),physical;
        if(!block||block>=usable||!resolve(data,blocks,block,&physical)||
           block==source||physical==old||physical==pool+slot)return false;
        for(unsigned m=0;m<n;m++)if((current?change->controls[m]:u16(data+0x69a+2*m))==block)return false;
    }
    for(unsigned n=0;n<4096;n++)out->data[n]=data[n];
    for(unsigned n=0;n<10;n++)out->metadata[n]=metadata[n];
    if(old!=source)w16(out->data+0x26+2*(old-pool),0xffff);
    w16(out->data+0x26+2*slot,source);
    w16(out->data+0x16,slot+1u);
    w32(out->data,change->global_counter+1u);w32(out->data+4,u32(data+4)-1u);
    w32(out->metadata,u32(data+4)-1u);w16(out->data+0xc,ring);w16(out->data+0xe,page+8u);
    /* Another CE may carry a newer FTL triplet than this context. Publishing
     * its old triplet with a new global counter would roll back unrelated
     * metadata. Use only the triplet selected by the caller's fresh admission. */
    for(unsigned n=0;n<3;n++)w16(out->data+0x69a+2*n,change->controls[n]);
    finish_checksums(out->data);
    out->source_crc=ln_crc32(data,4096);out->factory_seal=factory->seal;
    out->source_row=change->source_row;out->destination_row=u16(data+0x68e +2*ring)*128u+page;
    out->failed_physical=old;out->replacement_physical=pool+slot;out->erase_required=ring!=active;
    out->seal=ln_crc32((const uint8_t *)out,offsetof(struct ln_n58_vfl_prepared,seal));
    return true;
}
bool ln_n58_vfl_prepared_valid(const struct ln_n58_vfl_prepared *p){
    return p&&!((uintptr_t)p&3u)&&span((uintptr_t)p,sizeof(*p))&&
        p->seal==ln_crc32((const uint8_t *)p,offsetof(struct ln_n58_vfl_prepared,seal));
}
