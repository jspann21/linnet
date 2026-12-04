#include "recovery_context_publish.h"
#include "journal_plan.h"
#include "boot_page.h"
#include "boot/include/sha256.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned k=0;k<n;k++)if(a[k]!=b[k])return false;return true;}
static bool identity(const uint8_t *p){unsigned a=0,b=0;for(unsigned k=0;k<32;k++){a|=p[k];b|=p[k]^255u;}return a&&b;}
static void hash(const uint8_t *data,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,data,n);ln_sha256_finish(&h,out);
}
static unsigned bits(unsigned n){unsigned count=0;while(n){n&=n-1u;count++;}return count;}
static bool fail(struct ln_n58_context_publish *p,unsigned error){
    p->error=error;p->phase=LN_N58_ROOT_ACTION_FAILED;p->active=false;return false;
}
static bool prepare(struct ln_n58_context_publish *p){
    if(p->index==3u){p->member++;p->index=0;}
    if(p->member==3u){p->phase=LN_N58_ROOT_ACTION_IDLE;p->ordinal=0;return true;}
    uint8_t digest[32];hash(p->table,4096u,digest);
    if(!equal(digest,p->sha256,32))return fail(p,LN_N58_ROOT_PUB_DATA);
    if(!ln_n58_context_frame_encode(&p->policy,p->table,p->member,p->index,p->work->frame)||
       !ln_n58_boot_page_encode(p->work->frame,p->work->raw,p->physical_bytes))return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    hash(p->work->raw,p->physical_bytes,p->expected);
    if(p->source_page[p->member][p->index]){
        p->ordinal=p->source_page[p->member][p->index]-1u;p->phase=LN_N58_ROOT_ACTION_COPY;
    }else{
        p->ordinal=p->append[p->member];p->phase=LN_N58_ROOT_ACTION_EMPTY;
        if(p->ordinal>=p->capacity)return fail(p,LN_N58_ROOT_PUB_SPACE);
    }
    return true;
}
static bool context_publish_begin(struct ln_n58_context_publish *p,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *current,const struct ln_n58_context_scan *m,
    const uint8_t *table,const uint8_t *claim,unsigned tears,struct ln_n58_context_publish_work *w,
    const uint8_t *evidence){
    if(((uintptr_t)p&3u)||((uintptr_t)h&7u)||((uintptr_t)maps&3u)||
       ((uintptr_t)m&3u)||((uintptr_t)w&31u))return false;
    const void *v[]={p,h,m,table,claim,w,maps};
    const unsigned n[]={sizeof(*p),sizeof(*h),sizeof(*m),4096,32,sizeof(*w),sizeof(*maps)};
    for(unsigned a=0;a<7;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],n[a],v[b],n[b]))return false;
    for(unsigned a=0;a<7;a++)if(!separate(v[a],n[a],m->table,4096)||
        !separate(v[a],n[a],maps->table,maps->reference.bytes))return false;
    if(!separate(m->table,4096,maps->table,maps->reference.bytes))return false;
    if(evidence){
        for(unsigned a=0;a<7;a++)if(!separate(evidence,1024,v[a],n[a]))return false;
        if(!separate(evidence,1024,m->table,4096)||
           !separate(evidence,1024,maps->table,maps->reference.bytes))return false;
    }
    if(current){
        if((uintptr_t)current&3u)return false;
        for(unsigned a=0;a<7;a++)if(!separate(v[a],n[a],current,sizeof(*current))||
            !separate(v[a],n[a],current->table,4096))return false;
        if(!separate(current,sizeof(*current),m->table,4096)||
           !separate(current,sizeof(*current),maps->table,maps->reference.bytes)||
           !separate(current,sizeof(*current),current->table,4096)||
           !separate(current->table,4096,maps->table,maps->reference.bytes)||
           !separate(current->table,4096,m->table,4096))return false;
    }
    if(p->active||p->unsafe_latched||!identity(claim)||(p->sequence&&equal(p->claim,claim,32))||
       !tears||tears>125u||!h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       h->latest_mask!=7u||h->latest_pristine_mask!=7u||h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       !h->epoch||h->epoch==UINT32_MAX||!h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       m->active||m->unsafe_latched||m->unreadable_mask||m->epoch!=h->epoch||m->capacity!=h->capacity||
       m->next!=3u*h->capacity||!ln_n58_context_validate(&m->policy,table,m->sha256)||
       (m->union_fragments&~7u)||!((m->complete&&!m->error&&m->union_fragments==7u)||
          (!m->complete&&m->error==LN_N58_RECOVERY_SCAN_MISSING&&m->union_fragments!=7u)))return false;
    if(!ln_n58_recovery_root_encode(&h->latest,w->canonical,w->projection))return false;
    uint8_t digest[32];hash(w->canonical,4096,digest);
    if(!equal(digest,h->latest_digest,32)||h->capacity!=128u-(h->latest.state.apple_bytes+1535u)/1536u)return false;
    struct ln_n58_recovery_root target=h->latest;
    bool open=(h->latest.state.flags&LN_N58_JOURNAL_ROOT_OPEN)!=0;
    if(evidence&&(open||target.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED))return false;
    if(!open){
        if(current||ln_read_le32(table+20)!=LN_N58_CONTEXT_INIT)return false;
        if(evidence){
            if(!ln_n58_context_original_admission(&m->policy,table,m->sha256)||
               !equal(table+LN_N58_CONTEXT_ADMISSION_OFFSET,evidence,1024))return false;
        }else{
            if(!equal(table+176,h->latest.state.context_sha256,32)||
               ln_read_le32(table+52)!=h->latest.state.control_usn||
               ln_read_le32(table+56)!=h->latest.state.data_sequence||
               !equal(table+208,(const uint8_t *)h->latest.state.vfl_sha256,128))return false;
            for(unsigned i=0;i<3;i++)if(ln_read_le16(table+64+2u*i)!=h->latest.state.controls[i])return false;
        }
        if(target.state.generation>=UINT64_MAX-1u)return false;
        target.state.generation++;target.state.flags=LN_N58_JOURNAL_ROOT_OPEN;
        target.state.mount_generation=target.state.generation;
        target.map_schema=1;target.map=maps->reference;
        /* OWN1 CLOSED prepares INITIAL, retaining its discovered USB block
         * size. Keeping CLOSED with the OPEN bit would be an invalid Root4
         * extension and must not bypass map or context policy validation. */
        if(target.native_ownership){
            if(target.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED)return false;
            target.native_ownership=LN_N58_RECOVERY_NATIVE_INITIAL;
        }
        for(unsigned i=0;i<32;i++){
            target.state.mount_nonce[i]=m->policy.recovery.mount_nonce[i];
            target.state.previous_sha256[i]=h->latest_digest[i];
        }
    }else if(!equal(m->sha256,h->latest.state.context_sha256,32)){
        if(!ln_n58_context_scan_matches(current,h,&h->latest,7)||
           ln_read_le32(current->table+20)!=LN_N58_CONTEXT_INIT||ln_read_le32(table+20)!=LN_N58_CONTEXT_DRAIN)return false;
    }else if(current)return false; /* Exact-context repair uses prepared only. */
    for(unsigned i=0;i<32;i++)target.state.context_sha256[i]=m->sha256[i];
    target.state.control_usn=ln_read_le32(table+52);target.state.data_sequence=ln_read_le32(table+56);
    for(unsigned i=0;i<3;i++)target.state.controls[i]=ln_read_le16(table+64+2u*i);
    for(unsigned i=0;i<128;i++)((uint8_t *)target.state.vfl_sha256)[i]=table[208+i];
    if(!equal(table+336,(const uint8_t *)h->latest.state.factory_sha256,128)||
       !ln_n58_recovery_scan_matches(maps,h,&target,7))return false;
    struct ln_n58_context_policy expected;
    if(!ln_n58_context_policy_from_root(&target,&expected)||
       !equal((const uint8_t *)&expected,(const uint8_t *)&m->policy,sizeof(expected)))return false;
    uint32_t free[3];unsigned union_bits=0;
    for(unsigned member=0;member<3;member++){
        if(m->high_water[member]!=h->high_water[member]||(m->fragments[member]&~7u)||
           (m->pristine[member]&~m->fragments[member]))return false;
        union_bits|=m->fragments[member];
        unsigned reserve=(3u-bits(m->pristine[member]))*(tears+1u);
        if(reserve>h->free_pages[member])return false;
        free[member]=h->free_pages[member]-reserve;
        for(unsigned index=0;index<3;index++){
            unsigned bit=1u<<index,offset=index*1404u,count=4096u-offset;if(count>1404u)count=1404u;
            if(m->location[member][index]>h->high_water[member]||
               ((m->fragments[member]&bit)!=0)!=(m->location[member][index]!=0)||
               ((m->fragments[member]&bit)&&!equal(m->table+offset,table+offset,count)))return false;
        }
    }
    struct ln_n58_journal_plan plan;
    if(union_bits!=m->union_fragments||!ln_n58_context_capacity(h->capacity,tears,maps->reference.fragments)||
       !ln_n58_journal_plan_map(h->capacity,free,h->latest.state.generation,
        tears,maps->reference.fragments+3u,0,true,&plan))return false;
    *p=(struct ln_n58_context_publish){.policy=m->policy,.table=table,.work=w,.epoch=h->epoch,
        .capacity=h->capacity,.physical_bytes=h->latest.state.physical_bytes,.sequence=1,.active=true};
    for(unsigned k=0;k<32;k++){p->sha256[k]=m->sha256[k];p->claim[k]=claim[k];p->head_sha256[k]=h->latest_digest[k];}
    for(unsigned member=0;member<3;member++){
        p->append[member]=h->high_water[member];
        for(unsigned index=0;index<3;index++)if(m->pristine[member]&(1u<<index))p->source_page[member][index]=m->location[member][index];
    }
    for(unsigned k=0;k<p->physical_bytes;k++)w->raw[k]=255;hash(w->raw,p->physical_bytes,p->erased);
    return prepare(p);
}
bool ln_n58_context_publish_begin(struct ln_n58_context_publish *p,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *current,const struct ln_n58_context_scan *m,
    const uint8_t *table,const uint8_t *claim,unsigned tears,struct ln_n58_context_publish_work *w){
    return context_publish_begin(p,h,maps,current,m,table,claim,tears,w,0);
}
bool ln_n58_context_publish_open_begin(struct ln_n58_context_publish *p,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *m,const uint8_t *table,const uint8_t *claim,
    unsigned tears,struct ln_n58_context_publish_work *w,const uint8_t *evidence){
    return evidence&&context_publish_begin(p,h,maps,0,m,table,claim,tears,w,evidence);
}
bool ln_n58_context_publish_action(const struct ln_n58_context_publish *p,struct ln_n58_root_action *out){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u))return false;
    if(!separate(p,sizeof(*p),out,sizeof(*out))||!separate(p->work,sizeof(*p->work),out,sizeof(*out))||
       !separate(p->table,4096u,out,sizeof(*out))||
       ((uintptr_t)p&3u)||((uintptr_t)out&3u)||!p->sequence)return false;
    *out=(struct ln_n58_root_action){.kind=p->phase,.sequence=p->sequence,.member=p->member,
        .ordinal=p->ordinal,.physical_bytes=p->physical_bytes};
    for(unsigned k=0;k<32;k++){out->claim[k]=p->claim[k];out->physical_sha256[k]=
        p->phase==LN_N58_ROOT_ACTION_EMPTY?p->erased[k]:p->expected[k];}
    return true;
}
bool ln_n58_context_publish_observe(struct ln_n58_context_publish *p,const struct ln_n58_root_event *e){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u))return false;
    if(!separate(p,sizeof(*p),e,sizeof(*e))||!separate(p->work,sizeof(*p->work),e,sizeof(*e))||
       !separate(p->table,4096u,e,sizeof(*e))||
       ((uintptr_t)p&3u)||((uintptr_t)e&3u)||!p->active)return false;
    if(e->sequence!=p->sequence||e->member!=p->member||e->ordinal!=p->ordinal||
       e->physical_bytes!=p->physical_bytes||!equal(e->claim,p->claim,32))return false;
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
        if(p->phase==LN_N58_ROOT_ACTION_VERIFY)p->append[p->member]++;
        p->verified[p->member]|=1u<<p->index;p->index++;
        if(!prepare(p))return false;break;
    case LN_N58_ROOT_ACTION_IDLE:{
        unsigned all=(1u<<3u)-1u;
        uint8_t digest[32];hash(p->table,4096u,digest);
        if(e->status!=LN_N58_ROOT_OBS_IDLE||p->verified[0]!=all||p->verified[1]!=all||p->verified[2]!=all)
            return fail(p,LN_N58_ROOT_PUB_IO);
        if(!equal(digest,p->sha256,32))return fail(p,LN_N58_ROOT_PUB_DATA);
        p->phase=LN_N58_ROOT_ACTION_DONE;p->active=false;break;
    }
    default:return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    }
    p->sequence++;return true;
}
