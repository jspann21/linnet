#include "recovery_scan.h"
#include "recovery_root_scan.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned bytes){return p&&(uintptr_t)p<=UINTPTR_MAX-bytes;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool fail(struct ln_n58_recovery_scan *s,unsigned error){s->error=error;s->active=false;return false;}
bool ln_n58_recovery_scan_begin(struct ln_n58_recovery_scan *s,
    const struct ln_n58_recovery_policy *p,const struct ln_n58_recovery_reference *r,
    unsigned capacity,uint32_t epoch,uint8_t *table,unsigned bytes){
    if(!separate(s,sizeof(*s),p,sizeof(*p))||!separate(s,sizeof(*s),r,sizeof(*r))||
       !separate(p,sizeof(*p),r,sizeof(*r))||!separate(s,sizeof(*s),table,bytes)||
       !separate(p,sizeof(*p),table,bytes)||!separate(r,sizeof(*r),table,bytes)||
       ((uintptr_t)s&3u)||!ln_n58_recovery_policy_valid(p)||!ln_n58_recovery_reference_valid(r)||
       s->active||s->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=s->epoch||
       !capacity||capacity>126u||r->fragments>capacity||bytes<r->bytes||bytes>LN_N58_RECOVERY_MAP_MAX)return false;
    *s=(struct ln_n58_recovery_scan){.policy=*p,.reference=*r,.table=table,
        .epoch=epoch,.capacity=capacity,.active=true};
    return true;
}
bool ln_n58_recovery_scan_page(struct ln_n58_recovery_scan *s,uint32_t epoch,
    unsigned member,unsigned ordinal,enum ln_n58_recovery_page status,
    const uint8_t *frame,uint8_t *fragment){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||member>=3u||ordinal>=s->capacity||
       s->next!=member*s->capacity+ordinal)return fail(s,LN_N58_RECOVERY_SCAN_ORDER);
    if(status==LN_N58_RECOVERY_UNCERTAIN){s->unsafe_latched=true;return fail(s,LN_N58_RECOVERY_SCAN_UNCERTAIN);}
    if(status<LN_N58_RECOVERY_RAW_FF||status>LN_N58_RECOVERY_UNREADABLE)return fail(s,LN_N58_RECOVERY_SCAN_ARGUMENT);
    bool decoded=status==LN_N58_RECOVERY_PRISTINE||status==LN_N58_RECOVERY_CORRECTED;
    if(decoded&&(!separate(s,sizeof(*s),frame,1536)||!separate(s,sizeof(*s),fragment,1404)||
       !separate(frame,1536,fragment,1404)||!separate(s->table,s->reference.bytes,frame,1536)||
       !separate(s->table,s->reference.bytes,fragment,1404)))return fail(s,LN_N58_RECOVERY_SCAN_ARGUMENT);
    s->next++;
    if(status==LN_N58_RECOVERY_RAW_FF)return true;
    s->high_water[member]=ordinal+1u;
    if(status==LN_N58_RECOVERY_UNREADABLE){s->unreadable_mask|=1u<<member;return true;}
    if(!decoded)return true;
    static const uint8_t magic[]={'L','N','N','4','R','M','F','1'};
    if(!ln_bytes_equal(frame,magic,8))return true;
    if(ln_read_le32(frame+1532)!=ln_crc32(frame,1532)){s->damaged_mask|=1u<<member;return true;}
    if(!ln_bytes_equal(frame+32,s->reference.sha256,32))return true;
    unsigned index=ln_read_le32(frame+20),count;
    if(!ln_n58_recovery_frame_decode(&s->policy,&s->reference,frame,member,index,fragment,1404,&count))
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
bool ln_n58_recovery_scan_finish(struct ln_n58_recovery_scan *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||s->next!=3u*s->capacity)return fail(s,LN_N58_RECOVERY_SCAN_ORDER);
    if(!ln_n58_recovery_reference_valid(&s->reference))return fail(s,LN_N58_RECOVERY_SCAN_ARGUMENT);
    unsigned all=(1u<<s->reference.fragments)-1u;
    if(s->union_fragments!=all)return fail(s,LN_N58_RECOVERY_SCAN_MISSING);
    if(!ln_n58_recovery_map_validate(&s->policy,s->table,s->reference.bytes,s->reference.sha256))
        return fail(s,LN_N58_RECOVERY_SCAN_TABLE);
    for(unsigned member=0;member<3;member++){
        if(s->fragments[member]==all)s->complete_mask|=1u<<member;
        if(s->pristine[member]==all)s->pristine_mask|=1u<<member;
    }
    s->active=false;s->complete=true;return true;
}

static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool policy_matches(const struct ln_n58_recovery_policy *p,const struct ln_n58_recovery_root *r){
    return p->banks==4u&&p->blocks==r->state.physical_blocks&&p->image_bytes==r->recovery_bytes&&
        p->wal_abi==r->wal_abi&&equal(p->installation_id,r->state.installation_id,32)&&
        equal(p->mount_nonce,r->state.mount_nonce,32)&&equal(p->image_sha256,r->recovery_sha256,32);
}
static bool reference_matches(const struct ln_n58_recovery_reference *a,const struct ln_n58_recovery_reference *b){
    return a->bytes==b->bytes&&a->fragments==b->fragments&&equal(a->sha256,b->sha256,32);
}
bool ln_n58_recovery_scan_matches(const struct ln_n58_recovery_scan *m,const struct ln_n58_recovery_root_scan *s,
    const struct ln_n58_recovery_root *r,unsigned mask){
    if(!span(s,sizeof(*s))||!span(r,sizeof(*r))||(((uintptr_t)s|(uintptr_t)r)&7u)||
       !mask||(mask&~7u)||!s->complete||s->active||s->error||s->unsafe_latched||s->unreadable_mask||
       !s->epoch||!s->capacity||s->capacity>126u||s->next!=3u*s->capacity||
       !ln_n58_recovery_root_same_membership(r,r)||!(r->state.flags&LN_N58_JOURNAL_ROOT_OPEN)||
       !m||!span(m,sizeof(*m))||((uintptr_t)m&3u)||!m->complete||m->active||m->error||
       m->unsafe_latched||m->unreadable_mask||m->epoch!=s->epoch||m->capacity!=s->capacity||
       m->next!=3u*s->capacity||!policy_matches(&m->policy,r)||!reference_matches(&m->reference,&r->map)||
       (m->complete_mask&~7u)||(m->pristine_mask&~m->complete_mask)||
       (m->complete_mask&mask)!=mask||(m->pristine_mask&mask)!=mask||
       !separate(m->table,m->reference.bytes,s,sizeof(*s))||!separate(m->table,m->reference.bytes,m,sizeof(*m))||
       !separate(m->table,m->reference.bytes,r,sizeof(*r))||
       !ln_n58_recovery_map_validate(&m->policy,m->table,m->reference.bytes,r->map.sha256))return false;
    unsigned all=(1u<<r->map.fragments)-1u;
    if(m->union_fragments!=all)return false;
    for(unsigned n=0;n<3;n++){
        if(m->high_water[n]!=s->high_water[n]||(m->fragments[n]&~all)||
           (m->pristine[n]&~m->fragments[n])||
           ((mask&(1u<<n))&&(m->fragments[n]!=all||m->pristine[n]!=all)))return false;
        for(unsigned k=0;k<r->map.fragments;k++)if(m->location[n][k]>s->high_water[n]||
            ((m->fragments[n]&(1u<<k))!=0)!=(m->location[n][k]!=0))return false;
    }
    return true;
}
