#include "recovery_pins.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
bool ln_n58_recovery_pins_build(struct ln_n58_recovery_pins *pins,
    const struct ln_n58_recovery_policy *p,const struct ln_n58_recovery_reference *r,
    const uint8_t *table,unsigned bytes){
    if(bytes>LN_N58_RECOVERY_MAP_MAX||((uintptr_t)pins&3u)||((uintptr_t)p&3u)||((uintptr_t)r&3u))return false;
    const void *v[]={pins,p,r,table};const unsigned n[]={sizeof(*pins),sizeof(*p),sizeof(*r),bytes};
    for(unsigned a=0;a<4;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],n[a],v[b],n[b]))return false;
    if(pins->complete||!ln_n58_recovery_reference_valid(r)||r->bytes!=bytes||
       !ln_n58_recovery_map_validate(p,table,bytes,r->sha256))return false;
    struct ln_n58_recovery_pins next={.banks=p->banks,.physical_blocks=p->blocks};
    for(unsigned k=0;k<32;k++){
        next.installation_id[k]=p->installation_id[k];next.mount_nonce[k]=p->mount_nonce[k];
        next.map_sha256[k]=r->sha256[k];next.recovery_sha256[k]=p->image_sha256[k];
    }
    unsigned entries=(bytes-132u)/12u;
    for(unsigned k=0;k<entries;k++){
        struct ln_n58_recovery_slice slice;if(!ln_n58_recovery_map_slice(table,bytes,k,&slice))return false;
        unsigned block=slice.row>>7,index=block>>3,bit=1u<<(block&7u);
        if(!(next.blocks[slice.ce][index]&bit))next.protected_blocks++;
        next.blocks[slice.ce][index]|=(uint8_t)bit;
    }
    next.complete=true;*pins=next;return true;
}
bool ln_n58_recovery_pins_protected(const struct ln_n58_recovery_pins *p,unsigned ce,uint32_t row){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u)||!p->complete||(p->banks!=2u&&p->banks!=4u)||
       (p->physical_blocks!=4096u&&p->physical_blocks!=8192u)||
       !p->protected_blocks||p->protected_blocks>1024u||ce>=p->banks||row>=p->physical_blocks*128u)return true;
    unsigned block=row>>7;return (p->blocks[ce][block>>3]&(1u<<(block&7u)))!=0;
}
