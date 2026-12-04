/* Linnet-owned Whimory context admission. Binary format offsets are recorded
 * in ../storage.md. Do not infer reusable blocks from erased endpoints or a
 * stale clean flag: later metadata requires replay and ownership recovery. */
#include "ftl_control.h"
static uint16_t u16(const uint8_t *p){return (uint16_t)(p[0]|((uint16_t)p[1]<<8));}
static uint32_t u32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void put(uint8_t *p,uint32_t v){for(unsigned n=0;n<4;n++)p[n]=(uint8_t)(v>>(8*n));}
static void reject(struct ln_n58_ftl_control *s,uint32_t error){
    if(!s->error)s->error=error;s->ownership_ready=0;s->phase=4;
}
static const uint8_t *log_record(const struct ln_n58_ftl_control *s,unsigned index){
    return s->context+0x1a4u+index*20u;
}
static bool in_control(const struct ln_n58_ftl_control *s,uint32_t page){
    for(unsigned n=0;n<3;n++)if(page/s->pages==s->controls[n])return true;
    return false;
}
void ln_n58_ftl_control_begin(struct ln_n58_ftl_control *s,uint32_t usable,
                              uint32_t pages,const uint16_t controls[3],uint8_t context[4096]){
    *s=(struct ln_n58_ftl_control){.phase=1,.usable=usable,.pages=pages,.context=context};
    if(!context||!controls||usable<=23||usable>8192||(pages!=256&&pages!=512)){
        reject(s,1);return;
    }
    for(unsigned n=0;n<3;n++){
        s->controls[n]=controls[n];
        s->append_page[n]=(uint16_t)pages;
        if(!controls[n]||controls[n]>=usable)reject(s,1);
        for(unsigned m=0;m<n;m++)if(controls[n]==controls[m])reject(s,1);
    }
}
void ln_n58_ftl_control_page(struct ln_n58_ftl_control *s,uint32_t page,int status,
                             const uint8_t metadata[10],const uint8_t data[4096]){
    if(s->phase!=1)return;
    if(s->scanned>=3*s->pages||page!=(uint32_t)s->controls[s->scanned/s->pages]*s->pages+s->scanned%s->pages){
        reject(s,2);return;
    }
    if(!(s->scanned%s->pages)){s->block_blank=0;s->block_usn=0;}
    s->scanned++;
    if(status<0){reject(s,3);return;}
    /* Remember the first erased slot within each block. Later nonblank pages
     * cannot be treated as an appendable clean tail after interruption. */
    if(!status){
        if(!s->block_blank)s->append_page[(s->scanned-1u)/s->pages]=(uint16_t)((s->scanned-1u)%s->pages);
        s->block_blank=1;return;
    }
    if(status!=1||!metadata||!data||metadata[8]!=255){reject(s,4);return;}
    if(s->block_blank){reject(s,6);return;}
    unsigned type=metadata[9];
    if(type!=0x43&&type!=0x44&&type!=0x45&&type!=0x46&&type!=0x47&&type!=0x49&&type!=0x4f){reject(s,4);return;}
    uint32_t usn=u32(metadata);
    if(!usn){reject(s,5);return;}
    if(s->block_usn&&usn>s->block_usn){reject(s,6);return;}
    s->block_usn=usn;
    if(!s->have_sequence){s->minimum=s->maximum=usn;s->have_sequence=1;}
    else{
        if(usn<s->minimum)s->minimum=usn;if(usn>s->maximum)s->maximum=usn;
        if(s->maximum-s->minimum>=0x80000000u){reject(s,5);return;}
    }
    if(!s->latest_type||usn<s->latest_usn){s->latest_usn=usn;s->latest_page=page;s->latest_type=(uint8_t)type;}
    else if(usn==s->latest_usn){
        if(page/s->pages!=s->latest_page/s->pages){reject(s,6);return;}
        if(page>s->latest_page){s->latest_page=page;s->latest_type=(uint8_t)type;}
    }else if(page/s->pages==s->latest_page/s->pages){reject(s,6);return;}
    if(type!=0x43)return;
    if(u32(data)!=usn||u32(metadata+4)!=UINT32_MAX||u32(data+0x318)!=page){reject(s,7);return;}
    if(s->have_commit&&usn==s->commit_usn){reject(s,8);return;}
    if(!s->have_commit||usn<s->commit_usn){
        /* Opaque fields outside the decoded prefix are still committed
         * state. Retain every byte for a future lossless publication; never
         * synthesize the rest of a context from zero-filled scratch. */
        for(unsigned n=0;n<4096;n++)s->context[n]=data[n];
        s->commit_page=page;s->commit_usn=usn;s->have_commit=1;
    }
}
static bool references(const struct ln_n58_ftl_control *s,unsigned offset,unsigned slots,unsigned used){
    if(used>slots)return false;
    for(unsigned n=0;n<slots;n++){
        uint32_t page=u32(s->context+offset+4*n);
        if(n<used){if(!in_control(s,page)||page==s->commit_page)return false;}
        else if(page&&page!=UINT32_MAX)return false;
    }
    return true;
}
void ln_n58_ftl_control_finish(struct ln_n58_ftl_control *s){
    if(s->phase!=1)return;
    if(s->scanned!=3*s->pages||!s->have_commit){reject(s,9);return;}
    const uint8_t *p=s->context;
    if(u32(p+0x31c)>1){reject(s,10);return;}
    for(unsigned n=0;n<3;n++)if(u16(p+0x312+2*n)!=s->controls[n]){reject(s,10);return;}
    s->free_count=u16(p+8);s->free_head=u16(p+10);
    if(s->free_count>20||s->free_head>=20){reject(s,11);return;}
    for(unsigned n=0;n<s->free_count;n++){
        unsigned slot=(s->free_head+n)%20,block=u16(p+14+slot*2);
        if(block>=s->usable){reject(s,11);return;}
        for(unsigned i=0;i<3;i++)if(block==s->controls[i]){reject(s,11);return;}
        for(unsigned m=0;m<n;m++)if(block==u16(p+14+((s->free_head+m)%20)*2)){reject(s,11);return;}
    }
    unsigned map_pages=(s->usable-23+2047)/2048,counter_pages=(s->usable+2047)/2048;
    unsigned log_pages=(17*s->pages+2047)/2048;
    if(!references(s,0x38,18,map_pages)||!references(s,0x80,36,counter_pages)||
       !references(s,0x110,17,log_pages)||!references(s,0x320,36,counter_pages)||
       !in_control(s,u32(p+0x3d0))){reject(s,12);return;}
    /* Seventeen ordinary logs share the twenty-block pool. Unused records
     * retain stale counters/logical IDs and pointers: only sb=FFFF marks
     * them unused. Never follow a stored Whimory RAM pointer. */
    for(unsigned n=0;n<17;n++){
        const uint8_t *log=log_record(s,n);unsigned block=u16(log+4),logical=u16(log+6);
        if(block==0xffffu)continue;
        unsigned used=u16(log+12),current=u16(log+14);uint32_t sequence=u32(log);
        if(block>=s->usable||logical>=s->usable-23u||!used||used>s->pages||current>used||
           !sequence||sequence>u32(p+4)||u32(log+16)>1){reject(s,21);return;}
        for(unsigned m=0;m<n;m++){
            const uint8_t *other=log_record(s,m);
            if(u16(other+4)!=0xffffu&&(u16(other+4)==block||u16(other+6)==logical)){reject(s,21);return;}
        }
        s->active_logs++;
    }
    if(s->active_logs+s->free_count!=20u){reject(s,22);return;}
    s->phase=(s->latest_page==s->commit_page&&s->latest_usn==s->commit_usn&&
              s->latest_type==0x43&&u32(p+0x31c)==1)?2:3;
}
unsigned ln_n58_ftl_control_reference_count(const struct ln_n58_ftl_control *s){
    if(s->phase!=2&&s->phase!=3)return 0;
    return (s->usable-23+2047)/2048+2*((s->usable+2047)/2048)+(17*s->pages+2047)/2048+1;
}
bool ln_n58_ftl_control_reference(const struct ln_n58_ftl_control *s,unsigned index,
                                  uint32_t *page,unsigned *type,unsigned *part){
    if(!page||!type||!part||index>=ln_n58_ftl_control_reference_count(s))return false;
    unsigned counts[]={(s->usable-23+2047)/2048,(s->usable+2047)/2048,
        (17*s->pages+2047)/2048,(s->usable+2047)/2048,1};
    const unsigned offsets[]={0x38,0x80,0x110,0x320,0x3d0},types[]={0x44,0x46,0x45,0x49,0x47};
    for(unsigned n=0;n<5;n++){
        if(index<counts[n]){*page=u32(s->context+offsets[n]+4*index);*type=types[n];*part=index;return true;}
        index-=counts[n];
    }
    return false;
}
void ln_n58_ftl_control_reference_admit(struct ln_n58_ftl_control *s,unsigned index,
                                        int status,const uint8_t metadata[10],
                                        const uint8_t data[4096],uint16_t map[8192]){
    uint32_t page;unsigned type,part;
    if(s->phase!=2&&s->phase!=3)return;
    if(index!=s->references_checked||!map||!ln_n58_ftl_control_reference(s,index,&page,&type,&part)){
        reject(s,13);return;
    }
    if(status!=1||!metadata||!data){reject(s,14);return;}
    uint32_t usn=u32(metadata),expected_index=0xffff0000u|part;
    if(metadata[8]!=255||metadata[9]!=type||u32(metadata+4)!=expected_index||
       usn<s->commit_usn||usn-s->commit_usn>=0x80000000u){reject(s,15);return;}
    /* References must name different pages, not just individually fit in a
     * control block. A repeated reference cannot publish two table parts. */
    for(unsigned n=0;n<index;n++){
        uint32_t other;unsigned t,p;
        if(!ln_n58_ftl_control_reference(s,n,&other,&t,&p)||other==page){reject(s,16);return;}
    }
    if(type==0x44){
        unsigned count=s->usable-23,first=part*2048u;
        for(unsigned n=0;n<2048&&first+n<count;n++)map[first+n]=u16(data+2*n);
    }else if(type==0x45){
        unsigned count=17*s->pages,first=part*2048u;
        for(unsigned n=0;n<2048&&first+n<count;n++){
            unsigned value=u16(data+2*n);
            if(value!=0xffffu&&value>=s->pages){reject(s,17);return;}
            unsigned slot=(first+n)/s->pages;
            const uint8_t *log=log_record(s,slot);
            if(value!=0xffffu&&u16(log+4)!=0xffffu){
                if(value>=u16(log+12)||(s->log_positions[slot][value/8u]&(1u<<(value%8u)))){
                    reject(s,23);return;
                }
                s->log_positions[slot][value/8u]|=(uint8_t)(1u<<(value%8u));
                s->log_current[slot]++;
            }
        }
    }
    s->references_checked++;
}
void ln_n58_ftl_control_ownership(struct ln_n58_ftl_control *s,
                                  const uint16_t map[8192],uint8_t occupied[8192]){
    if(s->phase!=2&&s->phase!=3)return;
    if(!map||!occupied||s->references_checked!=ln_n58_ftl_control_reference_count(s)){
        reject(s,18);return;
    }
    for(unsigned n=0;n<8192;n++)occupied[n]=0;
    for(unsigned n=0;n<3;n++)occupied[s->controls[n]]=1;
    for(unsigned n=0;n<s->usable-23;n++){
        unsigned block=map[n];
        if(block>=s->usable||occupied[block]){reject(s,19);return;}
        occupied[block]=1;
    }
    for(unsigned n=0;n<s->free_count;n++){
        unsigned block=u16(s->context+14+2*((s->free_head+n)%20));
        if(occupied[block]){reject(s,20);return;}
        occupied[block]=1;
    }
    for(unsigned n=0;n<17;n++){
        const uint8_t *log=log_record(s,n);unsigned block=u16(log+4);
        if(block==0xffffu)continue;
        if(occupied[block]||s->log_current[n]!=u16(log+14)){reject(s,24);return;}
        occupied[block]=1;
    }
    for(unsigned n=0;n<s->usable;n++)if(!occupied[n]){reject(s,25);return;}
    /* Slot18 is merge scratch, not another ordinary log-offset table. Saved
     * Apple contexts retain this record even after its block is reassigned
     * to a different logical owner. Report its current owner independently;
     * never reserve, free or erase a block based on this stale record. */
    unsigned scratch=u16(log_record(s,17)+4);s->scratch_owner=UINT32_MAX;
    if(scratch!=0xffffu){
        s->scratch_class=4;
        for(unsigned n=0;n<s->usable-23;n++)if(map[n]==scratch){s->scratch_class=1;s->scratch_owner=n;}
        for(unsigned n=0;n<s->free_count;n++)if(u16(s->context+14+2*((s->free_head+n)%20))==scratch)
            s->scratch_class=2;
        for(unsigned n=0;n<17;n++)if(u16(log_record(s,n)+4)==scratch)s->scratch_class=3;
    }
    s->ownership_ready=1;
    /* Even a complete historical ownership table is not allocation authority
     * after a dirty mount. Active log reconciliation, interrupted publication,
     * bad-block replacement and the extra log record still need admission. */
}
void ln_n58_ftl_control_logs(const struct ln_n58_ftl_control *s,uint32_t out[16]){
    if(!out)return;
    for(unsigned n=0;n<16;n++)out[n]=0;
    out[0]=s->active_logs;out[1]=s->free_count;out[2]=s->scratch_class;out[3]=s->scratch_owner;
    if(!s->have_commit)return;
    const uint8_t *scratch=log_record(s,17);
    out[4]=u16(scratch+4);out[5]=u16(scratch+6);out[6]=u16(scratch+12);
    out[7]=u16(scratch+14);out[8]=u32(scratch);out[9]=u32(scratch+16);
    for(unsigned n=0;n<17;n++)out[10]+=s->log_current[n];
    out[11]=s->ownership_ready;out[12]=s->phase;out[13]=s->error;
    /* out14/15 remain zero: neither allocation nor scratch lifecycle writes
     * are qualified by a historical ownership audit. */
}
void ln_n58_ftl_control_status(const struct ln_n58_ftl_control *s,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    const uint8_t magic[]={'L','N','N','4','F','T','L','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t v[]={s->phase,s->error,s->scanned,s->commit_page,s->commit_usn,
        s->latest_page,s->latest_usn,s->latest_type,s->free_count,s->free_head,
        s->have_commit?u32(s->context+4):0,s->usable,s->pages,0};
    for(unsigned n=0;n<14;n++)put(out+8+4*n,v[n]);
}
void ln_n58_ftl_control_append(const struct ln_n58_ftl_control *s,uint32_t out[14]){
    if(!out)return;
    for(unsigned n=0;n<14;n++)out[n]=0;
    if(!s)return;
    bool complete=(s->phase==2||s->phase==3)&&!s->error&&s->have_commit&&
        (s->pages==256||s->pages==512)&&s->scanned==3u*s->pages;
    for(unsigned n=0;n<3;n++)if(s->append_page[n]>s->pages)complete=false;
    out[0]=s->phase;out[1]=s->error;out[2]=complete;out[3]=s->pages;
    for(unsigned n=0;n<3;n++){
        out[4+2*n]=s->controls[n];out[5+2*n]=complete?s->append_page[n]:UINT32_MAX;
        if(complete)out[12]+=s->pages-s->append_page[n];
    }
    out[10]=s->commit_page;out[11]=s->latest_page;
    /* out13 stays zero: an erased append suffix is not write authority. */
}
