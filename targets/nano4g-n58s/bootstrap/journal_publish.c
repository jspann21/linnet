#include "journal_publish.h"
#include "journal_plan.h"
#include "boot_page.h"
#include "boot/include/sha256.h"
static bool span(uintptr_t p,unsigned bytes){return p&&p<=UINTPTR_MAX-bytes;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(x,an)&&span(y,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static bool empty_claim(const uint8_t *p){
    unsigned any=0,different=0;for(unsigned n=0;n<32;n++){any|=p[n];different|=p[n]^255u;}
    return !any||!different;
}
static void hash(const uint8_t *data,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,data,n);ln_sha256_finish(&h,out);
}
static bool fail(struct ln_n58_root_publish *p,unsigned error){
    p->error=error;p->phase=LN_N58_ROOT_ACTION_FAILED;p->active=false;return false;
}
static bool prepare(struct ln_n58_root_publish *p){
    while(p->member<3u&&(!(p->required&(1u<<p->member))||(p->verified&(1u<<p->member))))p->member++;
    if(p->member==3u){p->phase=LN_N58_ROOT_ACTION_IDLE;p->ordinal=0;return true;}
    if(!ln_n58_journal_frame_encode(p->work->canonical,p->member,p->work->frame)||
       !ln_n58_boot_page_encode(p->work->frame,p->work->raw,p->desired.physical_bytes))return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    hash(p->work->raw,p->desired.physical_bytes,p->expected);
    if(p->source_page[p->member]){
        p->ordinal=p->source_page[p->member]-1u;p->phase=LN_N58_ROOT_ACTION_COPY;
    }else{
        p->ordinal=p->append[p->member];p->phase=LN_N58_ROOT_ACTION_EMPTY;
        if(p->ordinal>=p->capacity)return fail(p,LN_N58_ROOT_PUB_SPACE);
    }
    return true;
}
bool ln_n58_root_publish_begin(struct ln_n58_root_publish *p,const struct ln_n58_root_scan *s,
    const uint8_t *desired,const uint8_t *claim,unsigned tears,struct ln_n58_root_publish_work *w){
    if(!separate(p,sizeof(*p),s,sizeof(*s))||!separate(p,sizeof(*p),w,sizeof(*w))||
       !separate(p,sizeof(*p),desired,4096)||!separate(p,sizeof(*p),claim,32)||
       !separate(s,sizeof(*s),w,sizeof(*w))||!separate(w,sizeof(*w),desired,4096)||
       !separate(w,sizeof(*w),claim,32)||(((uintptr_t)p|(uintptr_t)s)&7u)||((uintptr_t)w&31u)||
       p->active||p->unsafe_latched||empty_claim(claim))return false;
    if(p->sequence&&equal(p->claim,claim,32))return false; /* Fresh admission only. */
    *p=(struct ln_n58_root_publish){0};p->work=w;
    if(tears<1u||tears>125u||!s->complete||s->error||s->unreadable_mask||
       !s->capacity||s->capacity>126u||s->next!=3u*s->capacity||
       !s->latest_mask||(s->latest_mask&~7u)||
       (s->latest_pristine_mask&~s->latest_mask))return fail(p,LN_N58_ROOT_PUB_SOURCE);
    if(!ln_n58_journal_root_decode(desired,&p->desired)||
       !ln_n58_journal_root_same_membership(&s->latest,&p->desired)||
       !ln_n58_journal_root_encode(&s->latest,w->raw))return fail(p,LN_N58_ROOT_PUB_SOURCE);
    uint8_t digest[32];hash(w->raw,4096,digest);
    if(!equal(digest,s->latest_digest,32)||s->capacity!=128u-(s->latest.apple_bytes+1535u)/1536u)
        return fail(p,LN_N58_ROOT_PUB_SOURCE);
    for(unsigned n=0;n<3;n++){
        if(s->high_water[n]>s->capacity||s->free_pages[n]!=s->capacity-s->high_water[n]||
           s->latest_page[n]>s->high_water[n]||
           ((s->latest_mask&(1u<<n))!=0)!=(s->latest_page[n]!=0))return fail(p,LN_N58_ROOT_PUB_SOURCE);
        p->append[n]=s->high_water[n];
    }
    hash(desired,4096,p->digest);
    bool same=equal(p->digest,s->latest_digest,32),semantic=equal(desired+820,w->raw+820,32);
    bool past=p->desired.generation<s->latest.generation&&semantic&&
        equal(p->desired.semantic_id,s->latest.semantic_id,32)&&p->desired.phase==LN_N58_JOURNAL_ROOT_STABLE;
    if(same||past){
        p->already_applied=true;p->desired=s->latest;
        for(unsigned n=0;n<4096;n++)w->canonical[n]=w->raw[n];
        for(unsigned n=0;n<32;n++)p->digest[n]=s->latest_digest[n];
        for(unsigned n=0;n<3;n++)if(s->latest_pristine_mask&(1u<<n))p->source_page[n]=s->latest_page[n];
    }else{
        if(p->desired.generation!=s->latest.generation+1u||
           !equal(p->desired.previous_sha256,s->latest_digest,32)||s->latest_mask!=7u||
           s->latest_pristine_mask!=7u)
            return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        struct ln_n58_journal_plan plan;
        if(p->desired.phase==LN_N58_JOURNAL_ROOT_INTENT){
            if(s->latest.phase!=LN_N58_JOURNAL_ROOT_STABLE||!semantic||
               equal(p->desired.operation_id,s->latest.operation_id,32)||
               !ln_n58_journal_plan(s->capacity,s->free_pages,s->latest.generation,tears,false,&plan)||
               p->desired.victim!=plan.victim[0])return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }else if(s->latest.phase==LN_N58_JOURNAL_ROOT_INTENT){
            unsigned victim=s->latest.victim;
            if(!semantic||!equal(p->desired.operation_id,s->latest.operation_id,32)||
               s->latest_page[victim]!=1u||s->high_water[victim]!=1u)return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }else{
            if(!equal(p->desired.operation_id,p->desired.semantic_id,32)||
               equal(p->desired.semantic_id,s->latest.semantic_id,32)||
               !ln_n58_journal_plan(s->capacity,s->free_pages,s->latest.generation,tears,true,&plan))
                return fail(p,LN_N58_ROOT_PUB_TRANSITION);
        }
        for(unsigned n=0;n<4096;n++)w->canonical[n]=desired[n];
    }
    p->capacity=s->capacity;p->required=p->desired.phase==LN_N58_JOURNAL_ROOT_INTENT?
        (7u&~(1u<<p->desired.victim)):7u;
    for(unsigned n=0;n<3;n++)if((p->required&(1u<<n))&&!p->source_page[n]&&p->append[n]>=p->capacity)
        return fail(p,LN_N58_ROOT_PUB_SPACE);
    for(unsigned n=0;n<p->desired.physical_bytes;n++)w->raw[n]=255;
    hash(w->raw,p->desired.physical_bytes,p->erased);
    for(unsigned n=0;n<32;n++)p->claim[n]=claim[n];
    p->sequence=1;p->active=true;return prepare(p);
}
bool ln_n58_root_publish_action(const struct ln_n58_root_publish *p,struct ln_n58_root_action *out){
    if(!separate(p,sizeof(*p),out,sizeof(*out))||((uintptr_t)p&7u)||((uintptr_t)out&3u)||!p->sequence||
       !separate(p->work,sizeof(*p->work),out,sizeof(*out)))return false;
    *out=(struct ln_n58_root_action){.kind=p->phase,.sequence=p->sequence,.member=p->member,
        .ordinal=p->ordinal,.physical_bytes=p->desired.physical_bytes};
    for(unsigned n=0;n<32;n++){out->claim[n]=p->claim[n];out->physical_sha256[n]=p->phase==LN_N58_ROOT_ACTION_EMPTY?p->erased[n]:p->expected[n];}
    return true;
}
bool ln_n58_root_publish_observe(struct ln_n58_root_publish *p,const struct ln_n58_root_event *e){
    if(!separate(p,sizeof(*p),e,sizeof(*e))||((uintptr_t)p&7u)||((uintptr_t)e&3u)||!p->active||
       !span((uintptr_t)p->work,sizeof(*p->work))||!separate(p->work,sizeof(*p->work),e,sizeof(*e)))return false;
    if(e->sequence!=p->sequence||e->member!=p->member||e->ordinal!=p->ordinal||
       e->physical_bytes!=p->desired.physical_bytes||!equal(e->claim,p->claim,32))return false;
    if(e->status==LN_N58_ROOT_OBS_UNCERTAIN){p->unsafe_latched=true;return fail(p,LN_N58_ROOT_PUB_UNCERTAIN);}
    if(e->status==LN_N58_ROOT_OBS_FAILED)return fail(p,LN_N58_ROOT_PUB_IO);
    if(p->sequence==UINT32_MAX)return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    switch(p->phase){
    case LN_N58_ROOT_ACTION_EMPTY:
        if(e->status!=LN_N58_ROOT_OBS_RAW_FF||!equal(e->physical_sha256,p->erased,32))return fail(p,LN_N58_ROOT_PUB_DATA);
        p->phase=LN_N58_ROOT_ACTION_PROGRAM;break;
    case LN_N58_ROOT_ACTION_PROGRAM:
        if(e->status!=LN_N58_ROOT_OBS_PROGRAM)return fail(p,LN_N58_ROOT_PUB_IO);
        p->phase=LN_N58_ROOT_ACTION_VERIFY;break;
    case LN_N58_ROOT_ACTION_COPY:case LN_N58_ROOT_ACTION_VERIFY:
        if(e->status!=LN_N58_ROOT_OBS_READ||!equal(e->physical_sha256,p->expected,32))return fail(p,LN_N58_ROOT_PUB_DATA);
        p->verified|=1u<<p->member;p->member++;if(!prepare(p))return false;break;
    case LN_N58_ROOT_ACTION_IDLE:
        if(e->status!=LN_N58_ROOT_OBS_IDLE||p->verified!=p->required)return fail(p,LN_N58_ROOT_PUB_IO);
        p->phase=LN_N58_ROOT_ACTION_DONE;p->active=false;break;
    default:return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    }
    p->sequence++;return true;
}
