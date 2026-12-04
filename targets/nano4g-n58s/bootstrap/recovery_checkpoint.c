#include "recovery_checkpoint.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool fail(struct ln_n58_recovery_checkpoint *s,unsigned e){s->error=e;s->active=false;return false;}
bool ln_n58_recovery_checkpoint_begin(struct ln_n58_recovery_checkpoint *s,
    const struct ln_n58_recovery_root_scan *h,uint32_t epoch,
    const uint8_t *table,unsigned bytes,const uint8_t *context,unsigned tears){
    if(!separate(s,sizeof(*s),h,sizeof(*h))||
       (bytes&&(!separate(s,sizeof(*s),table,bytes)||!separate(h,sizeof(*h),table,bytes)))||
       ((uintptr_t)s&3u)||((uintptr_t)h&7u)||
       s->active||s->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=s->epoch||
       !tears||tears>125u||bytes>LN_N58_RECOVERY_MAP_MAX)return false;
    struct ln_n58_recovery_policy policy={0};struct ln_n58_recovery_reference reference={0};
    struct ln_n58_context_policy context_policy={0};
    if(!h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||h->epoch!=epoch||
       !h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       h->latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT||h->latest.state.victim>=3u)return false;
    if(h->latest.state.flags&LN_N58_JOURNAL_ROOT_OPEN){
        if(!ln_n58_recovery_root_scan_map(h,epoch,&policy,&reference)||bytes!=reference.bytes||
           !ln_n58_recovery_map_validate(&policy,table,bytes,reference.sha256)||
           !separate(s,sizeof(*s),context,4096)||!separate(h,sizeof(*h),context,4096)||
           !separate(table,bytes,context,4096)||!ln_n58_context_policy_from_root(&h->latest,&context_policy)||
           !ln_n58_context_validate(&context_policy,context,h->latest.state.context_sha256))return false;
    }else if(bytes||table||context||!ln_n58_recovery_root_same_membership(&h->latest,&h->latest))return false;
    unsigned fragments=reference.fragments+(context?3u:0u);
    unsigned attempts=(fragments+1u)*(tears+1u);
    if(attempts+(tears+1u)>h->capacity)return false;
    *s=(struct ln_n58_recovery_checkpoint){.policy=policy,.reference=reference,.table=table,
        .context=context,.context_policy=context_policy,
        .epoch=epoch,.victim=h->latest.state.victim,.capacity=h->capacity,.attempt_limit=attempts,
        .record_attempts=tears+1u,.active=true};
    for(unsigned n=0;n<32;n++){
        s->head_sha256[n]=h->latest_digest[n];
        if(context)s->context_sha256[n]=h->latest.state.context_sha256[n];
    }
    return true;
}
bool ln_n58_recovery_checkpoint_page(struct ln_n58_recovery_checkpoint *s,uint32_t epoch,
    unsigned ordinal,enum ln_n58_checkpoint_page status,const uint8_t *frame,uint8_t *scratch,uint8_t *fragment){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||ordinal>=s->capacity||s->next!=ordinal)return fail(s,2);
    if(status==LN_N58_CHECKPOINT_UNCERTAIN){s->unsafe_latched=true;return fail(s,3);}
    if(status<LN_N58_CHECKPOINT_RAW_FF||status>=LN_N58_CHECKPOINT_UNREADABLE)return fail(s,4);
    bool decoded=status==LN_N58_CHECKPOINT_PRISTINE||status==LN_N58_CHECKPOINT_CORRECTED;
    if(decoded){
        const void *p[]={s,s->table,frame,scratch,fragment,s->context};
        const unsigned n[]={sizeof(*s),s->reference.bytes,1536,4096,1404,s->context?4096u:0u};
        for(unsigned a=0;a<6;a++)for(unsigned b=0;b<a;b++)
            if(n[a]&&n[b]&&!separate(p[a],n[a],p[b],n[b]))return fail(s,1);
    }
    s->next++;
    if(status==LN_N58_CHECKPOINT_RAW_FF)return true;
    s->high_water=ordinal+1u;
    if(s->high_water>s->attempt_limit+s->record_attempts-1u)return fail(s,5);
    if(!decoded)return true;
    const uint8_t map_magic[]={'L','N','N','4','R','M','F','1'};
    const uint8_t context_magic[]={'L','N','N','4','C','T','F','1'};
    if(equal(frame,context_magic,8)){
        if(!s->context||s->checkpoint_page)return fail(s,6);
        unsigned index=ln_read_le32(frame+20),bytes;
        if(!ln_n58_context_frame_decode(&s->context_policy,s->context_sha256,frame,s->victim,index,fragment,&bytes)||
           !equal(fragment,s->context+index*1404u,bytes))return fail(s,6);
        unsigned bit=1u<<(s->reference.fragments+index);s->fragments|=bit;
        if(status==LN_N58_CHECKPOINT_PRISTINE)s->pristine|=bit;
        return true;
    }
    if(equal(frame,map_magic,8)){
        if(s->checkpoint_page)return fail(s,6);
        unsigned index=ln_read_le32(frame+20),bytes;
        if(!ln_n58_recovery_frame_decode(&s->policy,&s->reference,frame,s->victim,index,fragment,1404,&bytes)||
           !equal(fragment,s->table+index*1404u,bytes))return fail(s,6);
        unsigned bit=1u<<index;s->fragments|=bit;
        if(status==LN_N58_CHECKPOINT_PRISTINE)s->pristine|=bit;
        return true;
    }
    struct ln_n58_recovery_root record;
    if(!ln_n58_recovery_root_frame_record(frame,s->victim,&record,scratch)||
       !equal(frame+32,s->head_sha256,32))return fail(s,7);
    unsigned all=(1u<<(s->reference.fragments+(s->context?3u:0u)))-1u;
    if(s->fragments!=all||s->pristine!=all)return fail(s,8);
    if(status==LN_N58_CHECKPOINT_PRISTINE){
        if(ordinal+1u>s->attempt_limit)return fail(s,5);
        s->checkpoint_page=ordinal+1u;
    }
    return true;
}
bool ln_n58_recovery_checkpoint_finish(struct ln_n58_recovery_checkpoint *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||s->next!=s->capacity)return fail(s,2);
    if(s->context&&(!ln_n58_recovery_map_validate(&s->policy,s->table,s->reference.bytes,s->reference.sha256)||
       !ln_n58_context_validate(&s->context_policy,s->context,s->context_sha256)))return fail(s,6);
    if(!s->checkpoint_page||s->checkpoint_page>s->attempt_limit||s->checkpoint_page>s->high_water||
       s->high_water-s->checkpoint_page>=s->record_attempts||
       s->fragments!=(1u<<(s->reference.fragments+(s->context?3u:0u)))-1u||s->pristine!=s->fragments)return fail(s,9);
    s->remaining_close_attempts=s->record_attempts-(s->high_water-s->checkpoint_page);
    s->active=false;s->complete=true;return true;
}
