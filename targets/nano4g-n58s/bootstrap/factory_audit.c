/* Original bounded factory-replica admission. Region and binary-record facts
 * are shared with the existing factory reader. No NAND commands or writes. */
#include "factory_audit.h"
#include "boot/include/sha256.h"
#include <stddef.h>
#include "boot/include/linnet_boot.h"
static uint32_t word(const uint8_t *p){return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static bool span(uintptr_t a,unsigned n){return a&&a<=UINTPTR_MAX-n;}
static bool overlap(uintptr_t a,unsigned an,uintptr_t b,unsigned bn){return a<b+bn&&b<a+an;}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static void digest(const uint8_t *data,uint8_t out[32]){
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,data,4096);ln_sha256_finish(&hash,out);
}
static bool source_valid(const struct ln_n58_factory_audit *s){
    const struct ln_n58_factory_bbt *r=s->source;
    return r&&r->blocks>=128u&&r->blocks<=8192u&&r->reserved_count&&r->reserved_count<=8u&&
        r->bitmap_bytes==(r->blocks+7u)/8u&&r->seal==s->source_seal&&
        ln_crc32((const uint8_t *)r,offsetof(struct ln_n58_factory_bbt,seal))==s->source_seal;
}
static void reject(struct ln_n58_factory_audit *s,uint32_t error){s->phase=3;if(!s->error)s->error=error;}
static bool reserved(const struct ln_n58_factory_bbt *r,unsigned block){
    for(unsigned n=0;n<r->reserved_count;n++)if(word(r->header+20+4*n)==block)return true;
    return false;
}
static void select_block(struct ln_n58_factory_audit *s){
    if(!source_valid(s)){reject(s,2);return;}
    const struct ln_n58_factory_bbt *r=s->source;
    unsigned region=r->blocks-s->floor,total=region+r->reserved_count;
    while(s->ordinal<total){
        unsigned ordinal=s->ordinal++,block=ordinal<region?s->floor+ordinal:word(r->header+20+4*(ordinal-region));
        if(ordinal>=region&&block>=s->floor)continue; /* Already covered. */
        if(!block||block>=r->blocks){reject(s,2);return;}
        if(!(r->bitmap[block/8u]&(1u<<(block%8u)))&&!reserved(r,block)){s->skipped++;continue;}
        s->block=block;s->page=0;return;
    }
    if(!s->baseline_seen||!s->records){reject(s,7);return;}
    s->phase=2;
}
bool ln_n58_factory_audit_begin(struct ln_n58_factory_audit *s,
    const struct ln_n58_factory_bbt *r,const uint8_t *data,const uint8_t *metadata,
    unsigned row,uint32_t epoch){
    uintptr_t a=(uintptr_t)s,b=(uintptr_t)r,c=(uintptr_t)data,d=(uintptr_t)metadata;
    if(!span(a,sizeof(*s))||(a&3u)||!span(b,sizeof(*r))||!span(c,4096)||!span(d,10)||
       overlap(a,sizeof(*s),b,sizeof(*r))||overlap(a,sizeof(*s),c,4096)||overlap(a,sizeof(*s),d,10))return false;
    *s=(struct ln_n58_factory_audit){.phase=3,.error=1};
    if(!epoch||r->blocks<128u||r->blocks>8192u||row/128u!=r->record_block)return false;
    struct ln_n58_factory_bbt checked;
    if(!ln_n58_factory_bbt_decode(data,metadata,r->blocks,r->record_block,&checked)||
       !equal((const uint8_t *)r,(const uint8_t *)&checked,sizeof checked))return false;
    *s=(struct ln_n58_factory_audit){.phase=1,.epoch=epoch,.source=r,.source_seal=r->seal,
        .baseline_row=row,.floor=r->blocks-r->blocks/10u};
    digest(data,s->digest);select_block(s);return s->phase==1;
}
bool ln_n58_factory_audit_target(const struct ln_n58_factory_audit *s,uint32_t *row){
    if(!s||!row||s->phase!=1||s->error||!source_valid(s)||s->block>=s->source->blocks||s->page>=128u)return false;
    *row=s->block*128u+s->page;return true;
}
bool ln_n58_factory_audit_matches(const struct ln_n58_factory_audit *s,const uint8_t *data){
    if(!s||!data||!s->epoch||!source_valid(s))return false;
    uint8_t actual[32];digest(data,actual);return equal(actual,s->digest,32);
}
void ln_n58_factory_audit_page(struct ln_n58_factory_audit *s,uint32_t row,
    int status,const uint8_t *data,const uint8_t *metadata){
    if(!s||s->phase!=1)return;
    uint32_t target;if(!ln_n58_factory_audit_target(s,&target)||row!=target){reject(s,3);return;}
    s->reads++;
    if(status<0||status>2){reject(s,4);return;}
    if(status==1){
        uintptr_t a=(uintptr_t)data,b=(uintptr_t)metadata,c=(uintptr_t)s;
        if(!span(a,4096)||!span(b,10)||overlap(a,4096,c,sizeof(*s))||overlap(b,10,c,sizeof(*s))){reject(s,4);return;}
        static const uint8_t prefix[]={'D','E','V','I','C','E','I','N','F','O'};
        if(equal(data,prefix,sizeof prefix)){
            struct ln_n58_factory_bbt checked;
            if(!ln_n58_factory_bbt_decode(data,metadata,s->source->blocks,s->block,&checked)){
                reject(s,5);return;
            }
            if(!ln_n58_factory_audit_matches(s,data)){reject(s,6);return;}
            s->records++;if(row==s->baseline_row)s->baseline_seen=1;
        }
    }
    if(++s->page==128u)select_block(s);
}
bool ln_n58_factory_audit_valid(const struct ln_n58_factory_audit *s,uint32_t epoch){
    return ln_n58_factory_audit_original_valid(s,epoch)&&!s->historical_excluded;
}
bool ln_n58_factory_audit_original_valid(const struct ln_n58_factory_audit *s,uint32_t epoch){
    return s&&s->phase==2&&!s->error&&epoch&&epoch==s->epoch&&s->baseline_seen&&s->records&&source_valid(s);
}
bool ln_n58_factory_audit_initial_skip(struct ln_n58_factory_audit *s,uint32_t row){
    uint32_t target;
    if(!s||!ln_n58_factory_audit_target(s,&target)||row!=target||
       s->block==s->source->record_block||reserved(s->source,s->block)||
       s->historical_excluded==UINT32_MAX)return false;
    s->historical_excluded++;
    if(++s->page==128u)select_block(s);
    return s->phase!=3;
}
void ln_n58_factory_audit_status(const struct ln_n58_factory_audit *s,uint32_t out[14]){
    if(!out)return;
    for(unsigned n=0;n<14;n++)out[n]=0;
    if(!s)return;
    const uint32_t v[]={s->phase,s->error,s->epoch,s->source_seal,s->floor,s->ordinal,
        s->block,s->page,s->reads,s->skipped,s->records,s->baseline_row,s->baseline_seen,s->historical_excluded};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
