#include "vfl_snapshot.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
#include <stddef.h>
static unsigned count(uint32_t bits){unsigned n=0;while(bits){bits&=bits-1u;n++;}return n;}
static bool complete(const struct ln_n58_vfl_snapshot *g){
    return g->next==8&&!g->conflict&&!(g->first_row&7u)&&g->first_row<=UINT32_MAX-7u&&
        !(g->valid_mask&g->failed_mask)&&(g->valid_mask|g->failed_mask)==255u&&count(g->valid_mask)>=5;
}
void ln_n58_vfl_snapshot_begin(struct ln_n58_vfl_snapshot *g,uint32_t row){
    if(!g)return;
    /* The first valid replica replaces the complete payload. Avoid clearing
     * 4 KiB for every erased group encountered during discovery. */
    g->first_row=row;g->next=g->valid_mask=g->failed_mask=g->conflict=g->seal=0;
    g->reserved[0]=g->reserved[1]=0;
    if((row&7u)||row>UINT32_MAX-7u)g->conflict=1;
}
void ln_n58_vfl_snapshot_page(struct ln_n58_vfl_snapshot *g,uint32_t row,bool valid,
    const uint8_t *data,const uint8_t *metadata){
    if(!g)return;
    if(g->next>=8||g->conflict||row!=g->first_row+g->next){g->conflict=1;g->seal=0;return;}
    g->seal=0;
    if(valid){
        if(!data||!metadata){g->conflict=1;return;}
        if(!g->valid_mask){
            for(unsigned n=0;n<4096;n++)g->data[n]=data[n];
            for(unsigned n=0;n<10;n++)g->metadata[n]=metadata[n];
        }else{
            for(unsigned n=0;n<4096;n++)if(g->data[n]!=data[n]){g->conflict=1;return;}
            for(unsigned n=0;n<10;n++)if(g->metadata[n]!=metadata[n]){g->conflict=1;return;}
        }
        g->valid_mask|=1u<<g->next;
    }else g->failed_mask|=1u<<g->next;
    g->next++;
}
void ln_n58_vfl_snapshot_finish(struct ln_n58_vfl_snapshot *g){
    if(!g)return;
    g->seal=0;
    if(complete(g))g->seal=ln_crc32((const uint8_t *)g,offsetof(struct ln_n58_vfl_snapshot,seal));
}
bool ln_n58_vfl_snapshot_valid(const struct ln_n58_vfl_snapshot *g){
    return g&&complete(g)&&g->seal==ln_crc32((const uint8_t *)g,offsetof(struct ln_n58_vfl_snapshot,seal));
}
#ifdef LINNET_N58_DEVICE_VFL
static const volatile uint32_t media_mode[]={0x344e4e4cu,0x314d5149u,1u,2u,0x344e4e4cu,0x444e454du};
static bool marked(const uint8_t *map,unsigned block){
    return map&&(map[block/8u]&(1u<<(block%8u)));
}
bool ln_n58_vfl_media_layout(const uint8_t *vfl,unsigned blocks,unsigned usable,const uint8_t *pins){
    if(media_mode[0]!=0x344e4e4cu||media_mode[1]!=0x314d5149u||media_mode[2]!=1u||
       media_mode[3]!=2u||media_mode[4]!=0x344e4e4cu||media_mode[5]!=0x444e454du||
       !vfl||blocks<128u||blocks>8192u||!usable||
       ln_read_le32(vfl+0x6da)!=0x10001u||ln_read_le16(vfl+0x696)!=usable)return false;
    unsigned pool=ln_read_le16(vfl+0x698),cursor=ln_read_le16(vfl+0x16);
    if(pool<usable||pool>=blocks||blocks-pool>820u||cursor>blocks-pool)return false;
    for(unsigned off=0x18;off<0x26;off+=2)if(ln_read_le16(vfl+off))return false;
    if(pins){
        if(marked(pins,0))return false;
        for(unsigned block=usable;block<pool;block++)if(marked(pins,block))return false;
    }
    uint8_t sources[1024]={0};
    for(unsigned slot=0;slot<blocks-pool;slot++){
        unsigned source=ln_read_le16(vfl+0x26+2u*slot);
        if(source==0xffffu||source==0xfff0u){
            if((source==0xfff0u&&slot<cursor)||marked(pins,pool+slot))return false;
            continue;
        }
        if(slot>=cursor||source>=blocks||marked(sources,source)||marked(pins,source)||
           (source>=usable&&marked(pins,pool+slot)))return false;
        sources[source/8u]|=(uint8_t)(1u<<(source%8u));
    }
    for(unsigned slot=0;slot<cursor;slot++){
        unsigned source=ln_read_le16(vfl+0x26+2u*slot);
        if(source!=0xffffu&&marked(sources,pool+slot))return false;
    }
    for(unsigned n=0;n<4;n++){
        unsigned ring=ln_read_le16(vfl+0x68eu+2u*n);
        if(!ring||ring>=usable||marked(pins,ring))return false;
    }
    return true;
}
#endif
