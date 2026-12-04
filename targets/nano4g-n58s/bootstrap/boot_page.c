#include "boot_page.h"
#include "bch.h"
static bool geometry(unsigned bytes){return bytes==4224u||bytes==4314u;}
static bool disjoint(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
bool ln_n58_boot_page_encode(const uint8_t *logical,uint8_t *raw,unsigned physical){
    if(!geometry(physical)||!disjoint(logical,1536,raw,physical))return false;
    for(unsigned n=0;n<physical;n++)raw[n]=255;
    for(unsigned chunk=0;chunk<3;chunk++){
        ln_n58_boot_ecc(logical+chunk*512,raw+chunk*538);
        for(unsigned n=0;n<512;n++)raw[chunk*538+26+n]=logical[chunk*512+n];
    }
    return true;
}
int ln_n58_boot_page_decode(uint8_t *raw,unsigned physical,bool correct,uint8_t *logical){
    if(!geometry(physical)||!disjoint(raw,physical,logical,1536))return -1;
    bool blank=true;
    for(unsigned n=0;n<1614;n++)if(raw[n]!=255u){blank=false;break;}
    if(blank)return -1;
    for(unsigned n=1614;n<physical;n++)if(raw[n]!=255u)return -1;
    unsigned total=0;
    for(unsigned chunk=0;chunk<3;chunk++){
        uint8_t *code=raw+chunk*538;
        if(correct){
#ifdef LINNET_N58_BCH_FAST
            int bits=ln_n58_bch_correct(code+26,0,0,code,26);
            if(bits<0)return -1;
            total+=(unsigned)bits;
#else
            return -1;
#endif
        }else if(!ln_n58_bch_exact(code+26,0,0,code,26))return -1;
    }
    for(unsigned chunk=0;chunk<3;chunk++)for(unsigned n=0;n<512;n++)
        logical[chunk*512+n]=raw[chunk*538+26+n];
    return (int)total;
}
