#include "native_wal.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool all(const uint8_t *p,unsigned n,unsigned value){for(unsigned j=0;j<n;j++)if(p[j]!=value)return false;return true;}
static bool identity(const uint8_t *p){return !all(p,32,0)&&!all(p,32,255);}
static void copy(uint8_t *d,const uint8_t *s,unsigned n){for(unsigned j=0;j<n;j++)d[j]=s[j];}
static void digest(const uint8_t *p,unsigned n,uint8_t d[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,d);
}
bool ln_n58_wal_policy_valid(const struct ln_n58_wal_policy *p){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u)||!ln_n58_context_policy_valid(&p->context)||
       p->context.recovery.banks!=4u||!identity(p->init_sha256)||p->units<7u||p->units>LN_N58_WAL_UNITS||
       p->seal!=ln_crc32((const uint8_t *)p,offsetof(struct ln_n58_wal_policy,seal)))return false;
    for(unsigned n=0;n<p->units;n++){
        const struct ln_n58_wal_unit *u=p->unit+n;
        if(u->reserved||u->ce>=4u||!u->block||u->block>=p->context.recovery.blocks)return false;
        if(n&&(p->unit[n-1].ce>u->ce||(p->unit[n-1].ce==u->ce&&p->unit[n-1].block>=u->block)))return false;
    }
    return all((const uint8_t *)(p->unit+p->units),(LN_N58_WAL_UNITS-p->units)*sizeof(p->unit[0]),0);
}
bool ln_n58_wal_policy_build(const struct ln_n58_context_policy *c,const uint8_t *init,const uint8_t *sha,
    struct ln_n58_wal_policy *out){
    const void *v[]={c,init,sha,out};const unsigned n[]={sizeof(*c),4096,32,sizeof(*out)};
    for(unsigned a=0;a<4;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],n[a],v[b],n[b]))return false;
    if(((uintptr_t)out&3u)||!ln_n58_context_validate(c,init,sha)||
       c->recovery.banks!=4u||ln_read_le32(init+20)!=LN_N58_CONTEXT_INIT)return false;
    struct ln_n58_wal_policy p={.context=*c};copy(p.init_sha256,sha,32);
    unsigned count=ln_read_le32(init+60);
    for(unsigned n=0;n<count;n++){
        const uint8_t *u=init+512+8u*n;
        if(u[5]!=LN_N58_CONTEXT_METADATA)continue;
        if(p.units==LN_N58_WAL_UNITS)return false;
        p.unit[p.units++]=(struct ln_n58_wal_unit){.block=ln_read_le16(u),.ce=u[4]};
    }
    p.seal=ln_crc32((const uint8_t *)&p,offsetof(struct ln_n58_wal_policy,seal));
    if(!ln_n58_wal_policy_valid(&p))return false;
    *out=p;return true;
}
unsigned ln_n58_wal_snapshot_parts(unsigned bytes){
    return bytes>=128u&&bytes<=LN_N58_WAL_SNAPSHOT_MAX?
        (bytes+LN_N58_WAL_SNAPSHOT_DATA-1u)/LN_N58_WAL_SNAPSHOT_DATA:0;
}
static bool lease_valid(const struct ln_n58_wal_policy *p,const struct ln_n58_wal_lease *l){
    if(!span(l,sizeof(*l))||((uintptr_t)l&7u)||!l->number||l->number==UINT64_MAX||l->reserved||
       !ln_n58_wal_snapshot_parts(l->snapshot_bytes)||!identity(l->snapshot_sha256)||
       (!identity(l->parent_sha256)&&!all(l->parent_sha256,32,0))||l->padding[0]||l->padding[1])return false;
    for(unsigned n=0;n<3;n++){
        unsigned member=l->members[n];
        if(member>=p->units||(l->retired[member>>3]&(1u<<(member&7u))))return false;
        for(unsigned j=0;j<n;j++)if(l->members[j]==member)return false;
    }
    unsigned retired=0;
    for(unsigned n=0;n<80;n++)if(l->retired[n>>3]&(1u<<(n&7u))){
        if(n>=p->units)return false;retired++;
    }
    return p->units-retired>=3u; /* A codec cannot prove future GC/spare capacity. */
}
static const uint8_t lease_magic[]={'L','N','N','4','W','L','S','1'};
bool ln_n58_wal_unreadable_valid(const struct ln_n58_wal_policy *p,
    const struct ln_n58_wal_lease *l,const uint32_t *unreadable){
    if(!ln_n58_wal_policy_valid(p)||!span(unreadable,12)||((uintptr_t)unreadable&3u)||
       (l&&!lease_valid(p,l)))return false;
    unsigned fresh=0;
    for(unsigned unit=0;unit<96u;unit++)if(unreadable[unit>>5]&(1u<<(unit&31u))){
        if(unit>=p->units)return false;
        if((!l||!(l->retired[unit>>3]&(1u<<(unit&7u))))&&++fresh>1u)return false;
    }
    return true;
}
/* Stronger than census admission: every flagged metadata domain must already
 * be excluded by this exact valid lease. No new retirement or reuse follows. */
bool ln_n58_wal_unreadable_retired(const struct ln_n58_wal_policy *p,
    const struct ln_n58_wal_lease *l,const uint32_t *unreadable){
    if(!l||!ln_n58_wal_unreadable_valid(p,l,unreadable))return false;
    for(unsigned unit=0;unit<p->units;unit++)
        if((unreadable[unit>>5]&(1u<<(unit&31u)))&&!(l->retired[unit>>3]&(1u<<(unit&7u))))return false;
    return true;
}
static const uint8_t head_magic[]={'L','N','N','4','W','H','D','1'};
static const uint8_t blob_magic[]={'L','N','N','4','W','B','F','1'};
bool ln_n58_wal_lease_encode(const struct ln_n58_wal_policy *p,const struct ln_n58_wal_lease *l,uint8_t *out){
    if(!ln_n58_wal_policy_valid(p)||!separate(p,sizeof(*p),l,sizeof(*l))||
       !separate(p,sizeof(*p),out,4096)||!separate(l,sizeof(*l),out,4096)||!lease_valid(p,l))return false;
    for(unsigned n=0;n<4096;n++)out[n]=255;
    copy(out,lease_magic,8);ln_write_le32(out+8,1);ln_write_le32(out+12,512);ln_write_le64(out+16,l->number);
    ln_write_le32(out+24,l->snapshot_bytes);ln_write_le32(out+28,ln_n58_wal_snapshot_parts(l->snapshot_bytes));
    for(unsigned n=0;n<3;n++)ln_write_le16(out+32+2u*n,l->members[n]);
    copy(out+40,p->context.recovery.installation_id,32);copy(out+72,p->context.recovery.mount_nonce,32);
    copy(out+104,p->init_sha256,32);copy(out+136,p->context.recovery.image_sha256,32);
    copy(out+168,l->snapshot_sha256,32);copy(out+200,l->parent_sha256,32);copy(out+232,l->retired,10);
    ln_write_le32(out+4092,ln_crc32(out,4092));return true;
}
bool ln_n58_wal_lease_decode(const struct ln_n58_wal_policy *p,const uint8_t *wire,struct ln_n58_wal_lease *out){
    if(!ln_n58_wal_policy_valid(p)||!separate(p,sizeof(*p),wire,4096)||!separate(p,sizeof(*p),out,sizeof(*out))||
       !separate(wire,4096,out,sizeof(*out))||((uintptr_t)out&7u)||!equal(wire,lease_magic,8)||
       ln_read_le32(wire+8)!=1u||ln_read_le32(wire+12)!=512u||!all(wire+38,2,255)||!all(wire+242,3850,255)||
       !equal(wire+40,p->context.recovery.installation_id,32)||!equal(wire+72,p->context.recovery.mount_nonce,32)||
       !equal(wire+104,p->init_sha256,32)||!equal(wire+136,p->context.recovery.image_sha256,32)||
       ln_read_le32(wire+4092)!=ln_crc32(wire,4092))return false;
    struct ln_n58_wal_lease l={.number=ln_read_le64(wire+16),.snapshot_bytes=ln_read_le32(wire+24)};
    for(unsigned n=0;n<3;n++)l.members[n]=ln_read_le16(wire+32+2u*n);
    copy(l.snapshot_sha256,wire+168,32);copy(l.parent_sha256,wire+200,32);copy(l.retired,wire+232,10);
    if(!lease_valid(p,&l)||ln_read_le32(wire+28)!=ln_n58_wal_snapshot_parts(l.snapshot_bytes))return false;
    *out=l;return true;
}
static bool head_valid(const struct ln_n58_wal_head *h,const struct ln_n58_wal_lease *lease){
    return span(h,sizeof(*h))&&!((uintptr_t)h&3u)&&h->generation&&h->generation!=UINT32_MAX&&
        h->body_bytes>=128u&&h->body_bytes<=LN_N58_WAL_BODY_MAX&&identity(h->parent_sha256)&&
        (h->generation!=1u||equal(h->parent_sha256,lease->snapshot_sha256,32));
}
bool ln_n58_wal_head_encode(const struct ln_n58_wal_policy *p,const uint8_t *lease,const struct ln_n58_wal_head *h,
    const uint8_t *body,uint8_t *out){
    if(!span(h,sizeof(*h))||((uintptr_t)h&3u)||h->body_bytes>LN_N58_WAL_BODY_MAX)return false;
    const void *v[]={p,lease,h,body,out};const unsigned sizes[]={sizeof(*p),4096,sizeof(*h),h->body_bytes,4096};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return false;
    struct ln_n58_wal_lease l;
    if(!ln_n58_wal_lease_decode(p,lease,&l)||!head_valid(h,&l))return false;
    uint8_t lease_sha[32],body_sha[32];digest(lease,4096,lease_sha);digest(body,h->body_bytes,body_sha);
    for(unsigned n=0;n<4096;n++)out[n]=255;
    copy(out,head_magic,8);ln_write_le32(out+8,1);ln_write_le32(out+12,256);ln_write_le64(out+16,l.number);
    ln_write_le32(out+24,h->generation);ln_write_le32(out+28,h->body_bytes);copy(out+32,lease_sha,32);
    copy(out+64,h->parent_sha256,32);copy(out+96,p->context.recovery.installation_id,32);
    copy(out+128,p->context.recovery.mount_nonce,32);copy(out+160,p->init_sha256,32);copy(out+192,body_sha,32);
    copy(out+256,body,h->body_bytes);ln_write_le32(out+4092,ln_crc32(out,4092));return true;
}
bool ln_n58_wal_head_decode(const struct ln_n58_wal_policy *p,const uint8_t *lease,const uint8_t *wire,struct ln_n58_wal_head *out){
    const void *v[]={p,lease,wire,out};const unsigned sizes[]={sizeof(*p),4096,4096,sizeof(*out)};
    for(unsigned a=0;a<4;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return false;
    if((uintptr_t)out&3u)return false;
    struct ln_n58_wal_lease l;
    if(!ln_n58_wal_lease_decode(p,lease,&l)||!equal(wire,head_magic,8)||ln_read_le32(wire+8)!=1u||
       ln_read_le32(wire+12)!=256u||ln_read_le64(wire+16)!=l.number||!all(wire+224,32,255)||
       !equal(wire+96,p->context.recovery.installation_id,32)||!equal(wire+128,p->context.recovery.mount_nonce,32)||
       !equal(wire+160,p->init_sha256,32)||ln_read_le32(wire+4092)!=ln_crc32(wire,4092))return false;
    struct ln_n58_wal_head h={.generation=ln_read_le32(wire+24),.body_bytes=ln_read_le32(wire+28)};
    copy(h.parent_sha256,wire+64,32);
    if(!head_valid(&h,&l)||!all(wire+256+h.body_bytes,3836u-h.body_bytes,255))return false;
    uint8_t sha[32];digest(lease,4096,sha);if(!equal(sha,wire+32,32))return false;
    digest(wire+256,h.body_bytes,sha);if(!equal(sha,wire+192,32))return false;
    *out=h;return true;
}
static bool snapshot_arguments(const struct ln_n58_wal_policy *p,const uint8_t *data,unsigned bytes,unsigned index,uint8_t *out){
    unsigned parts=ln_n58_wal_snapshot_parts(bytes);
    return parts&&index<parts&&ln_n58_wal_policy_valid(p)&&separate(p,sizeof(*p),data,bytes)&&
       separate(p,sizeof(*p),out,4096)&&separate(data,bytes,out,4096);
}
static void snapshot_frame(const struct ln_n58_wal_policy *p,const uint8_t *data,unsigned bytes,unsigned index,
    const uint8_t sha[32],uint8_t *out){
    unsigned parts=ln_n58_wal_snapshot_parts(bytes);
    unsigned offset=index*3932u,count=bytes-offset;if(count>3932u)count=3932u;
    for(unsigned n=0;n<4096;n++)out[n]=255;
    copy(out,blob_magic,8);const unsigned words[]={1,160,4096,bytes,parts,index};
    for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4u*n,words[n]);
    copy(out+32,sha,32);copy(out+64,p->init_sha256,32);copy(out+96,p->context.recovery.installation_id,32);
    copy(out+128,p->context.recovery.mount_nonce,32);copy(out+160,data+offset,count);
    ln_write_le32(out+4092,ln_crc32(out,4092));
}
bool ln_n58_wal_snapshot_encode(const struct ln_n58_wal_policy *p,const uint8_t *data,unsigned bytes,unsigned index,uint8_t *out){
    if(!snapshot_arguments(p,data,bytes,index,out))return false;
    uint8_t sha[32];digest(data,bytes,sha);snapshot_frame(p,data,bytes,index,sha,out);return true;
}
bool ln_n58_wal_snapshot_encode_digest(const struct ln_n58_wal_policy *p,const uint8_t *data,unsigned bytes,unsigned index,
    const uint8_t sha[32],uint8_t *out){
    if(!snapshot_arguments(p,data,bytes,index,out)||!separate(sha,32,out,4096))return false;
    snapshot_frame(p,data,bytes,index,sha,out);return true;
}
bool ln_n58_wal_snapshot_decode(const struct ln_n58_wal_policy *p,unsigned bytes,const uint8_t *sha,
    unsigned index,const uint8_t *wire,uint8_t *out,unsigned *copied){
    const void *v[]={p,sha,wire,out,copied};const unsigned sizes[]={sizeof(*p),32,4096,3932,sizeof(*copied)};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return false;
    unsigned parts=ln_n58_wal_snapshot_parts(bytes);
    if(!parts||index>=parts||!ln_n58_wal_policy_valid(p)||((uintptr_t)copied&3u)||!identity(sha)||
       !equal(wire,blob_magic,8)||ln_read_le32(wire+8)!=1u||ln_read_le32(wire+12)!=160u||
       ln_read_le32(wire+16)!=4096u||ln_read_le32(wire+20)!=bytes||ln_read_le32(wire+24)!=parts||
       ln_read_le32(wire+28)!=index||!equal(wire+32,sha,32)||!equal(wire+64,p->init_sha256,32)||
       !equal(wire+96,p->context.recovery.installation_id,32)||!equal(wire+128,p->context.recovery.mount_nonce,32)||
       ln_read_le32(wire+4092)!=ln_crc32(wire,4092))return false;
    unsigned offset=index*3932u,count=bytes-offset;if(count>3932u)count=3932u;
    if(!all(wire+160+count,3932u-count,255))return false;
    copy(out,wire+160,count);*copied=count;return true;
}
