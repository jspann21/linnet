#include "recovery_context_scan.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned bytes){return p&&(uintptr_t)p<=UINTPTR_MAX-bytes;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool fail(struct ln_n58_context_scan *s,unsigned error){s->error=error;s->active=false;return false;}
bool ln_n58_context_scan_begin(struct ln_n58_context_scan *s,
    const struct ln_n58_context_policy *p,const uint8_t *digest,
    unsigned capacity,uint32_t epoch,uint8_t *table,unsigned bytes){
    if(!separate(s,sizeof(*s),p,sizeof(*p))||!separate(s,sizeof(*s),digest,32)||
       !separate(p,sizeof(*p),digest,32)||!separate(s,sizeof(*s),table,bytes)||
       !separate(p,sizeof(*p),table,bytes)||!separate(digest,32,table,bytes)||
       ((uintptr_t)s&3u)||!ln_n58_context_policy_valid(p)||
       s->active||s->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=s->epoch||
       !capacity||capacity>126u||capacity<3u||bytes!=4096u)return false;
    unsigned any=0,different=0;for(unsigned n=0;n<32;n++){any|=digest[n];different|=digest[n]^255u;}
    if(!any||!different)return false;
    *s=(struct ln_n58_context_scan){.policy=*p,.table=table,
        .epoch=epoch,.capacity=capacity,.active=true};
    for(unsigned n=0;n<32;n++)s->sha256[n]=digest[n];
    return true;
}
bool ln_n58_context_scan_page(struct ln_n58_context_scan *s,uint32_t epoch,
    unsigned member,unsigned ordinal,enum ln_n58_recovery_page status,
    const uint8_t *frame,uint8_t *fragment){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||member>=3u||ordinal>=s->capacity||
       s->next!=member*s->capacity+ordinal)return fail(s,LN_N58_RECOVERY_SCAN_ORDER);
    if(status==LN_N58_RECOVERY_UNCERTAIN){s->unsafe_latched=true;return fail(s,LN_N58_RECOVERY_SCAN_UNCERTAIN);}
    if(status<LN_N58_RECOVERY_RAW_FF||status>LN_N58_RECOVERY_UNREADABLE)return fail(s,LN_N58_RECOVERY_SCAN_ARGUMENT);
    bool decoded=status==LN_N58_RECOVERY_PRISTINE||status==LN_N58_RECOVERY_CORRECTED;
    if(decoded&&(!separate(s,sizeof(*s),frame,1536)||!separate(s,sizeof(*s),fragment,1404)||
       !separate(frame,1536,fragment,1404)||!separate(s->table,4096u,frame,1536)||
       !separate(s->table,4096u,fragment,1404)))return fail(s,LN_N58_RECOVERY_SCAN_ARGUMENT);
    s->next++;
    if(status==LN_N58_RECOVERY_RAW_FF)return true;
    s->high_water[member]=ordinal+1u;
    if(status==LN_N58_RECOVERY_UNREADABLE){s->unreadable_mask|=1u<<member;return true;}
    if(!decoded)return true;
    static const uint8_t magic[]={'L','N','N','4','C','T','F','1'};
    if(!ln_bytes_equal(frame,magic,8))return true;
    if(ln_read_le32(frame+1532)!=ln_crc32(frame,1532)){s->damaged_mask|=1u<<member;return true;}
    if(!ln_bytes_equal(frame+32,s->sha256,32))return true;
    unsigned index=ln_read_le32(frame+20),count;
    if(!ln_n58_context_frame_decode(&s->policy,s->sha256,frame,member,index,fragment,&count))
        return fail(s,LN_N58_RECOVERY_SCAN_BINDING);
    unsigned bit=1u<<index,offset=index*1404u;
    if(s->union_fragments&bit){
        if(!ln_bytes_equal(s->table+offset,fragment,count))return fail(s,LN_N58_RECOVERY_SCAN_CONFLICT);
    }else{
        for(unsigned n=0;n<count;n++)s->table[offset+n]=fragment[n];
        s->union_fragments|=bit;
    }
    s->fragments[member]|=bit;
    if(status==LN_N58_RECOVERY_PRISTINE){s->pristine[member]|=bit;s->location[member][index]=ordinal+1u;}
    else if(!(s->pristine[member]&bit))s->location[member][index]=ordinal+1u;
    return true;
}
bool ln_n58_context_scan_finish(struct ln_n58_context_scan *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||s->next!=3u*s->capacity)return fail(s,LN_N58_RECOVERY_SCAN_ORDER);
    unsigned all=7u;
    if(s->union_fragments!=all)return fail(s,LN_N58_RECOVERY_SCAN_MISSING);
    if(!ln_n58_context_validate(&s->policy,s->table,s->sha256))
        return fail(s,LN_N58_RECOVERY_SCAN_TABLE);
    for(unsigned member=0;member<3;member++){
        if(s->fragments[member]==all)s->complete_mask|=1u<<member;
        if(s->pristine[member]==all)s->pristine_mask|=1u<<member;
    }
    s->active=false;s->complete=true;return true;
}
bool ln_n58_context_scan_matches(const struct ln_n58_context_scan *s,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_root *r,unsigned mask){
    if(!span(s,sizeof(*s))||!span(h,sizeof(*h))||!span(r,sizeof(*r))||
       ((uintptr_t)s&3u)||(((uintptr_t)h|(uintptr_t)r)&7u)||!mask||(mask&~7u)||
       !s->complete||s->active||s->error||s->unsafe_latched||s->unreadable_mask||
       !h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       s->epoch!=h->epoch||!s->epoch||!s->capacity||s->capacity>126u||
       s->capacity!=h->capacity||s->next!=3u*h->capacity||h->next!=s->next||
       s->union_fragments!=7u||(s->complete_mask&~7u)||(s->pristine_mask&~s->complete_mask)||
       (s->pristine_mask&mask)!=mask||!separate(s,sizeof(*s),s->table,4096)||
       !separate(h,sizeof(*h),s->table,4096)||!separate(r,sizeof(*r),s->table,4096))return false;
    struct ln_n58_context_policy p;
    if(!ln_n58_context_policy_from_root(r,&p)||!ln_bytes_equal((const uint8_t *)&p,(const uint8_t *)&s->policy,sizeof(p))||
       !ln_bytes_equal(s->sha256,r->state.context_sha256,32)||
       !ln_n58_context_validate(&p,s->table,r->state.context_sha256)||
       ln_read_le32(s->table+52)!=r->state.control_usn||ln_read_le32(s->table+56)!=r->state.data_sequence||
       !ln_bytes_equal(s->table+208,(const uint8_t *)r->state.vfl_sha256,128)||
       !ln_bytes_equal(s->table+336,(const uint8_t *)r->state.factory_sha256,128))return false;
    for(unsigned n=0;n<3;n++){
        if(ln_read_le16(s->table+64+2u*n)!=r->state.controls[n]||s->high_water[n]!=h->high_water[n]||
           h->high_water[n]>h->capacity||h->free_pages[n]!=h->capacity-h->high_water[n]||
           (s->fragments[n]&~7u)||(s->pristine[n]&~s->fragments[n])||
           ((mask&(1u<<n))&&(s->fragments[n]!=7u||s->pristine[n]!=7u)))return false;
        for(unsigned k=0;k<3;k++)if(s->location[n][k]>h->high_water[n]||
           ((s->fragments[n]&(1u<<k))!=0)!=(s->location[n][k]!=0))return false;
    }
    return true;
}

