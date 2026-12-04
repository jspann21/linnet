#include "native_wal_state.h"
#include "boot/include/linnet_bytes.h"
_Static_assert(sizeof(struct ln_n58_wal_data_unit)==24,"Native data unit layout changed");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool all(const uint8_t *p,unsigned n,unsigned v){for(unsigned j=0;j<n;j++)if(p[j]!=v)return false;return true;}
static bool identity(const uint8_t *p){return !all(p,32,0)&&!all(p,32,255);}
static bool pins_match(const struct ln_n58_wal_policy *p,const struct ln_n58_recovery_pins *r){
    return span(r,sizeof(*r))&&!((uintptr_t)r&3u)&&r->complete&&r->banks==4u&&
        r->physical_blocks==p->context.recovery.blocks&&r->protected_blocks&&r->protected_blocks<=1024u&&
        identity(r->map_sha256)&&equal(r->installation_id,p->context.recovery.installation_id,32)&&
        equal(r->mount_nonce,p->context.recovery.mount_nonce,32)&&equal(r->recovery_sha256,p->context.recovery.image_sha256,32);
}
unsigned ln_n58_wal_state_bytes(unsigned units){return units&&units<=80u?132u+24u*units:0;}
static void get(const uint8_t *p,struct ln_n58_wal_data_unit *u){
    u->block=ln_read_le16(p);u->virtual_block=ln_read_le16(p+2);u->ce=p[4];u->phase=p[5];u->append=p[6];u->reserved=p[7];
    for(unsigned n=0;n<16;n++)u->committed[n]=p[8+n];
}
static bool unit_valid(const struct ln_n58_wal_policy *p,const struct ln_n58_recovery_pins *pins,
    const struct ln_n58_wal_data_unit *u){
    if(!u->block||u->block>=p->context.recovery.blocks||u->ce>=4u||u->reserved||
       u->phase>LN_N58_WAL_DATA_RETIRED||u->append>128u||
       ln_n58_recovery_pins_protected(pins,u->ce,(uint32_t)u->block*128u))return false;
    if(u->phase==LN_N58_WAL_DATA_RETIRED){
        return u->virtual_block==UINT16_MAX&&u->append==128u&&all(u->committed,16,0);
    }
    if(!u->virtual_block||u->virtual_block>=p->context.usable)return false;
    if(u->phase==LN_N58_WAL_DATA_ERASE&&u->append)return false;
    unsigned byte=u->append/8u,bit=u->append%8u;
    if(bit){
        if(u->committed[byte]>>bit)return false;
        byte++;
    }
    return all(u->committed+byte,sizeof(u->committed)-byte,0);
}
static void read_unit(const void *v,unsigned index,bool wire,struct ln_n58_wal_data_unit *out){
    if(wire)get((const uint8_t *)v+24u*index,out);
    else *out=((const struct ln_n58_wal_data_unit *)v)[index];
}
static bool units_valid(const struct ln_n58_wal_policy *p,const struct ln_n58_recovery_pins *pins,
    const void *v,unsigned count,bool wire){
    /* Both physical lists are ordered by chip and block. Every live virtual
     * group has one unit on each chip, so its first member must be on CE0. */
    struct {uint16_t vb;uint8_t members;} groups[80u/4u];
    unsigned group_count=0,metadata=0,previous=0;
    for(unsigned n=0;n<count;n++){
        struct ln_n58_wal_data_unit u;read_unit(v,n,wire,&u);
        if(!unit_valid(p,pins,&u))return false;
        unsigned key=((unsigned)u.ce<<16)|u.block;
        if(key<=previous)return false;
        previous=key;
        while(metadata<p->units){
            const struct ln_n58_wal_unit *m=p->unit+metadata;
            unsigned reserved=((unsigned)m->ce<<16)|m->block;
            if(reserved>key)break;
            if(reserved==key)return false;
            metadata++;
        }
        if(u.phase==LN_N58_WAL_DATA_RETIRED)continue;
        unsigned j=0;
        while(j<group_count&&groups[j].vb!=u.virtual_block)j++;
        if(j==group_count){
            if(u.ce||group_count==sizeof(groups)/sizeof(groups[0]))return false;
            groups[j].vb=u.virtual_block;groups[j].members=0;group_count++;
        }
        unsigned member=1u<<u.ce;
        if(groups[j].members&member)return false;
        groups[j].members|=(uint8_t)member;
    }
    for(unsigned j=0;j<group_count;j++)if(groups[j].members!=15u)return false;
    return group_count!=0;
}
static const uint8_t magic[]={'L','N','N','4','W','S','T','1'};
bool ln_n58_wal_state_encode(const struct ln_n58_wal_policy *p,const struct ln_n58_recovery_pins *pins,
    uint32_t minimum,const struct ln_n58_wal_state *s,uint8_t *out,unsigned bytes){
    if(!ln_n58_wal_policy_valid(p)||!separate(p,sizeof(*p),pins,sizeof(*pins))||!pins_match(p,pins)||
       !span(s,sizeof(*s))||((uintptr_t)s&3u)||bytes!=ln_n58_wal_state_bytes(s->units)||
       !bytes||((uintptr_t)s->unit&3u)||!minimum||minimum==UINT32_MAX||s->sequence<minimum||
       s->sequence==UINT32_MAX||s->sequence-minimum>=0x80000000u||!identity(s->baseline_sha256))return false;
    const void *v[]={p,pins,s,s->unit,out};const unsigned sizes[]={sizeof(*p),sizeof(*pins),sizeof(*s),24u*s->units,bytes};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return false;
    if(!units_valid(p,pins,s->unit,s->units,false))return false;
    for(unsigned n=0;n<bytes;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const unsigned words[]={1,128,bytes,s->sequence,s->units,0};for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4u*n,words[n]);
    for(unsigned n=0;n<32;n++){out[32+n]=s->baseline_sha256[n];out[64+n]=p->init_sha256[n];}
    for(unsigned n=0;n<s->units;n++){
        const struct ln_n58_wal_data_unit *u=s->unit+n;uint8_t *d=out+128+24u*n;
        ln_write_le16(d,u->block);ln_write_le16(d+2,u->virtual_block);d[4]=u->ce;d[5]=u->phase;d[6]=u->append;d[7]=0;
        for(unsigned j=0;j<16;j++)d[8+j]=u->committed[j];
    }
    ln_write_le32(out+bytes-4u,ln_crc32(out,bytes-4u));return true;
}
bool ln_n58_wal_state_decode(const struct ln_n58_wal_policy *p,const struct ln_n58_recovery_pins *pins,
    uint32_t minimum,const uint8_t *baseline,const uint8_t *wire,unsigned bytes,struct ln_n58_wal_state_view *out){
    const void *v[]={p,pins,baseline,wire,out};const unsigned sizes[]={sizeof(*p),sizeof(*pins),32,bytes,sizeof(*out)};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return false;
    if(!ln_n58_wal_policy_valid(p)||!pins_match(p,pins)||!minimum||minimum==UINT32_MAX||!identity(baseline)||
       ((uintptr_t)out&3u)||bytes<156u||bytes>2052u||!equal(wire,magic,8)||
       ln_read_le32(wire+8)!=1u||ln_read_le32(wire+12)!=128u||ln_read_le32(wire+16)!=bytes||
       ln_read_le32(wire+28)||!equal(wire+32,baseline,32)||!equal(wire+64,p->init_sha256,32)||
       !all(wire+96,32,255)||ln_read_le32(wire+bytes-4u)!=ln_crc32(wire,bytes-4u))return false;
    unsigned count=ln_read_le32(wire+24),sequence=ln_read_le32(wire+20);
    if(bytes!=ln_n58_wal_state_bytes(count)||sequence<minimum||sequence==UINT32_MAX||sequence-minimum>=0x80000000u||
       !units_valid(p,pins,wire+128,count,true))return false;
    *out=(struct ln_n58_wal_state_view){.wire=wire,.bytes=bytes,.sequence=sequence,.units=count};return true;
}
bool ln_n58_wal_state_unit(const struct ln_n58_wal_state_view *v,unsigned index,struct ln_n58_wal_data_unit *out){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!separate(v,sizeof(*v),out,sizeof(*out))||
       ((uintptr_t)out&3u)||v->bytes!=ln_n58_wal_state_bytes(v->units)||index>=v->units||
       !separate(v->wire,v->bytes,out,sizeof(*out)))return false;
    get(v->wire+128+24u*index,out);return true;
}
bool ln_n58_wal_state_committed(const struct ln_n58_wal_state_view *v,unsigned unit,unsigned page){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->wire,v->bytes)||
       v->bytes!=ln_n58_wal_state_bytes(v->units)||unit>=v->units||page>=128u)return false;
    const uint8_t *u=v->wire+128+24u*unit;
    return u[5]==LN_N58_WAL_DATA_ACTIVE&&page<u[6]&&(u[8+(page>>3)]&(1u<<(page&7u)));
}
