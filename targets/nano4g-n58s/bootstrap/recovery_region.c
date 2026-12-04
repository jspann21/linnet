#include "recovery_region.h"
#include "boot_page.h"
#include "boot/include/linnet_bytes.h"
static bool span(uintptr_t p,unsigned n){return p&&p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return span(x,an)&&span(y,bn)&&(x+an<=y||y+bn<=x);
}
static bool all(const uint8_t *p,unsigned n,unsigned value){for(unsigned i=0;i<n;i++)if(p[i]!=value)return false;return true;}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static bool fail(struct ln_n58_recovery_region *r,unsigned e){r->error=e;r->active=false;return false;}
static bool image_header(const uint8_t *p,unsigned bytes,bool primary){
    static const uint8_t magic[]={'8','7','2','0','2','.','0'};
    if(!equal(p,magic,7)||p[7]!=(primary?4u:3u))return false;
    uint32_t entry=ln_read_le32(p+8),body=ln_read_le32(p+12),data=ln_read_le32(p+16),
        cert=ln_read_le32(p+20),certificate=ln_read_le32(p+24);
    return body>=16u&&!(body&15u)&&data<=0x24c00u&&data==bytes-1536u&&body<=data&&
        entry<body&&!(entry&3u)&&data-body>=129u&&cert==body+128u&&certificate==data-cert;
}
bool ln_n58_recovery_region_begin(struct ln_n58_recovery_region *r,const struct ln_n58_recovery_root *expected,uint32_t epoch,uint8_t *scratch){
    if(!separate(r,sizeof(*r),expected,sizeof(*expected))||(((uintptr_t)r|(uintptr_t)expected)&7u)||
       !separate(r,sizeof(*r),scratch,4096)||!separate(expected,sizeof(*expected),scratch,4096)||
       r->active||r->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=r->epoch)return false;
    *r=(struct ln_n58_recovery_region){.epoch=epoch};
    if(!ln_n58_recovery_root_scan_begin(&r->scan,expected,epoch,scratch))return fail(r,1);
    ln_sha256_init(&r->prefix);r->active=true;return true;
}
bool ln_n58_recovery_region_page(struct ln_n58_recovery_region *r,uint32_t epoch,unsigned bank,unsigned row,
    enum ln_n58_region_read status,uint8_t *raw,uint8_t *logical,uint8_t *canonical){
    if(!r||((uintptr_t)r&7u)||!span((uintptr_t)r,sizeof(*r))||!r->active||r->epoch!=epoch)return false;
    if(bank>=4u||row>=128u||r->next!=bank*128u+row)return fail(r,2);
    if(status==LN_N58_REGION_UNCERTAIN){r->unsafe_latched=true;return fail(r,3);}
    if(status!=LN_N58_REGION_READ&&status!=LN_N58_REGION_UNREADABLE)return fail(r,1);
    if(status==LN_N58_REGION_READ&&(!separate(r,sizeof(*r),raw,4352)||!separate(r,sizeof(*r),logical,1536)||
       !separate(r,sizeof(*r),canonical,4096)||!separate(raw,4352,logical,1536)||
       !separate(raw,4352,canonical,4096)||!separate(logical,1536,canonical,4096)))return fail(r,1);
    const struct ln_n58_journal_root *m=&r->scan.membership.state;
    unsigned bytes=bank?m->apple_bytes:m->bootstrap_bytes,rows=(bytes+1535u)/1536u;
    r->next++;
    bool read=status==LN_N58_REGION_READ,blank=read&&all(raw,m->physical_bytes,255u);
    if(!read)r->unreadable|=1u<<bank;
    int corrected=read&&!blank?ln_n58_boot_page_decode(raw,m->physical_bytes,true,logical):-1;
    if(corrected>=0)r->corrected[bank]+=(unsigned)corrected;
    if(row<rows){
        if(corrected>0)r->prefix_corrected[bank]+=(unsigned)corrected;
        if(corrected<0)r->prefix_bad|=1u<<bank;
        else{
            unsigned offset=row*1536u,count=bytes-offset;if(count>1536u)count=1536u;
            if((!row&&!image_header(logical,bytes,bank==0))||!all(logical+count,1536u-count,0))r->prefix_bad|=1u<<bank;
            ln_sha256_update(&r->prefix,logical,count);
        }
        if(row+1u==rows){
            ln_sha256_finish(&r->prefix,r->prefix_sha256[bank]);
            const uint8_t *expected=bank?m->apple_sha256:m->bootstrap_sha256;
            if(!equal(r->prefix_sha256[bank],expected,32))r->prefix_bad|=1u<<bank;
            if(!(r->prefix_bad&(1u<<bank)))r->prefix_good|=1u<<bank;
        }
    }else if(!bank){
        if(corrected<0||!all(logical,1536,0))r->primary_tail_bad=1;
    }else{
        enum ln_n58_root_page page=!read?LN_N58_ROOT_UNREADABLE:blank?LN_N58_ROOT_RAW_FF:
            corrected<0?LN_N58_ROOT_DAMAGED:corrected?LN_N58_ROOT_CORRECTED_FRAME:LN_N58_ROOT_FRAME;
        if(!ln_n58_recovery_root_scan_page(&r->scan,epoch,bank-1u,row-rows,page,logical,canonical))return fail(r,4);
    }
    if(row==127u&&bank<3u)ln_sha256_init(&r->prefix);
    return true;
}
bool ln_n58_recovery_region_finish(struct ln_n58_recovery_region *r,uint32_t epoch){
    if(!r||((uintptr_t)r&7u)||!span((uintptr_t)r,sizeof(*r))||!r->active||r->epoch!=epoch)return false;
    if(r->next!=512u)return fail(r,2);
    r->active=false;
    if(!ln_n58_recovery_root_scan_finish(&r->scan,epoch)){r->error=4;return false;}
    r->complete=true;
    return true; /* Prefix masks still require separate recovery/admission policy. */
}
