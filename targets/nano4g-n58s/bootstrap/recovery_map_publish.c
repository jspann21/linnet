#include "recovery_map_publish.h"
#include "journal_plan.h"
#include "boot_page.h"
#include "boot/include/sha256.h"
#include "recovery_context.h"
#include "native_wal_relocate_map.h"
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
static bool fail(struct ln_n58_recovery_map_publish *p,unsigned error){
    p->error=error;p->phase=LN_N58_ROOT_ACTION_FAILED;p->active=false;return false;
}
static bool prepare(struct ln_n58_recovery_map_publish *p){
    if(p->index==p->reference.fragments){p->member++;p->index=0;}
    if(p->member==3u){p->phase=LN_N58_ROOT_ACTION_IDLE;p->ordinal=0;return true;}
    uint8_t digest[32];hash(p->table,p->reference.bytes,digest);
    if(!equal(digest,p->reference.sha256,32))return fail(p,LN_N58_ROOT_PUB_DATA);
    if(!ln_n58_recovery_frame_encode(&p->policy,p->table,p->reference.bytes,p->member,p->index,p->work->frame)||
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
static bool begin(struct ln_n58_recovery_map_publish *p,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_scan *m,
    const uint8_t *table,unsigned bytes,const uint8_t *claim,unsigned tears,struct ln_n58_recovery_map_work *w,bool active){
    if(bytes>LN_N58_RECOVERY_MAP_MAX||((uintptr_t)p&3u)||((uintptr_t)h&7u)||
       ((uintptr_t)m&3u)||((uintptr_t)w&31u))return false;
    const void *v[]={p,h,m,table,claim,w};const unsigned n[]={sizeof(*p),sizeof(*h),sizeof(*m),bytes,32,sizeof(*w)};
    for(unsigned a=0;a<6;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],n[a],v[b],n[b]))return false;
    if(p->active||p->unsafe_latched||!identity(claim)||(p->sequence&&equal(p->claim,claim,32))||
       !tears||tears>125u||!h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       h->latest_mask!=7u||h->latest_pristine_mask!=7u||
       (active?(h->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||
           h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE):h->latest.state.flags!=0u)||
       h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||!h->epoch||
       !h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       m->active||m->unsafe_latched||m->unreadable_mask||m->epoch!=h->epoch||m->capacity!=h->capacity||
       m->next!=3u*h->capacity||m->reference.bytes!=bytes||!ln_n58_recovery_reference_valid(&m->reference)||
       !ln_n58_recovery_map_validate(&m->policy,table,bytes,m->reference.sha256))return false;
    unsigned all=(1u<<m->reference.fragments)-1u;
    if((m->union_fragments&~all)||
       !((m->complete&&!m->error&&m->union_fragments==all)||
         (!m->complete&&m->error==LN_N58_RECOVERY_SCAN_MISSING&&m->union_fragments!=all)))return false;
    if(!separate(p,sizeof(*p),m->table,bytes)||!separate(w,sizeof(*w),m->table,bytes)||
       !separate(h,sizeof(*h),m->table,bytes)||!separate(m,sizeof(*m),m->table,bytes)||
       !span(m->table,bytes)||m->policy.banks!=4u||m->policy.blocks!=h->latest.state.physical_blocks||
       m->policy.image_bytes!=h->latest.recovery_bytes||m->policy.wal_abi!=h->latest.wal_abi||
       !equal(m->policy.installation_id,h->latest.state.installation_id,32)||
       !equal(m->policy.image_sha256,h->latest.recovery_sha256,32)||
       !ln_n58_recovery_root_encode(&h->latest,w->canonical,w->projection))return false;
    uint8_t digest[32];hash(w->canonical,4096,digest);
    if(!equal(digest,h->latest_digest,32)||h->capacity!=128u-(h->latest.state.apple_bytes+1535u)/1536u)return false;
    uint32_t free[3];unsigned union_bits=0;
    for(unsigned member=0;member<3;member++){
        if(h->high_water[member]>h->capacity||h->free_pages[member]!=h->capacity-h->high_water[member]||
           m->high_water[member]!=h->high_water[member]||(m->fragments[member]&~all)||
           (m->pristine[member]&~m->fragments[member]))return false;
        union_bits|=m->fragments[member];
        /* Map preparation precedes INIT context preparation. Reserve all three
         * additional context fragments, then OPEN and a complete K_R+3 GC. */
        unsigned reserve=(m->reference.fragments-bits(m->pristine[member])+3u)*(tears+1u);
        if(reserve>h->free_pages[member])return false;
        free[member]=h->free_pages[member]-reserve;
        for(unsigned index=0;index<m->reference.fragments;index++){
            unsigned bit=1u<<index,offset=index*1404u,count=bytes-offset;if(count>1404u)count=1404u;
            if(m->location[member][index]>h->high_water[member]||
               ((m->fragments[member]&bit)!=0)!=(m->location[member][index]!=0))return false;
            if((m->fragments[member]&bit)&&!equal(m->table+offset,table+offset,count))return false;
        }
    }
    struct ln_n58_journal_plan plan;
    if(union_bits!=m->union_fragments||!ln_n58_context_capacity(h->capacity,tears,m->reference.fragments)||
       !ln_n58_journal_plan_map(h->capacity,free,h->latest.state.generation,
        tears,m->reference.fragments+3u,0,true,&plan))return false;
    *p=(struct ln_n58_recovery_map_publish){.policy=m->policy,.reference=m->reference,.table=table,
        .work=w,.epoch=h->epoch,.capacity=h->capacity,.physical_bytes=h->latest.state.physical_bytes,
        .sequence=1,.active=true};
    for(unsigned k=0;k<32;k++){p->claim[k]=claim[k];p->head_sha256[k]=h->latest_digest[k];}
    for(unsigned member=0;member<3;member++){
        p->append[member]=h->high_water[member];
        for(unsigned index=0;index<m->reference.fragments;index++)
            if(m->pristine[member]&(1u<<index))p->source_page[member][index]=m->location[member][index];
    }
    for(unsigned k=0;k<p->physical_bytes;k++)w->raw[k]=255;hash(w->raw,p->physical_bytes,p->erased);
    return prepare(p);
}
bool ln_n58_recovery_map_publish_begin(struct ln_n58_recovery_map_publish *p,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_scan *m,
    const uint8_t *table,unsigned bytes,const uint8_t *claim,unsigned tears,struct ln_n58_recovery_map_work *w){
    return begin(p,h,m,table,bytes,claim,tears,w,false);
}
bool ln_n58_recovery_map_publish_active_begin(struct ln_n58_recovery_map_publish *p,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_scan *old_maps,
    const struct ln_n58_recovery_scan *proposed,const struct ln_n58_relocate_map *capture,
    const uint8_t *claim,unsigned tears,struct ln_n58_recovery_map_work *w){
    if(!span(capture,sizeof(*capture))||!span(h,sizeof(*h))||!span(proposed,sizeof(*proposed))||
       !span(p,sizeof(*p))||!span(w,sizeof(*w))||!ln_n58_relocate_map_valid(capture)||
       h->epoch<capture->epoch||h->epoch-capture->epoch>1u||
       !equal(capture->root_sha256,h->latest_digest,32u)||
       !ln_n58_recovery_scan_matches(old_maps,h,&h->latest,7u)||
       proposed->reference.bytes!=capture->reference.bytes||
       proposed->reference.fragments!=capture->reference.fragments||
       !equal(proposed->reference.sha256,capture->reference.sha256,32u))return false;
    const struct ln_n58_wal_mount *m=capture->mount;
    const void *in[]={capture,capture->io,m,m->work,m->root,m->source,m->init,m->map,
        capture->files,capture->files->adapter,old_maps,old_maps->table};
    const unsigned sizes[]={sizeof(*capture),sizeof(*capture->io),sizeof(*m),sizeof(*m->work),sizeof(*m->root),
        sizeof(*m->source),4096u,m->map_bytes,sizeof(*capture->files),sizeof(*capture->files->adapter),
        sizeof(*old_maps),old_maps->reference.bytes};
    for(unsigned n=0;n<sizeof(in)/sizeof(in[0]);n++)
        if(!separate(p,sizeof(*p),in[n],sizes[n])||!separate(w,sizeof(*w),in[n],sizes[n]))return false;
    return begin(p,h,proposed,capture->table,capture->bytes,claim,tears,w,true);
}
bool ln_n58_recovery_map_publish_action(const struct ln_n58_recovery_map_publish *p,struct ln_n58_root_action *out){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u))return false;
    if(!separate(p,sizeof(*p),out,sizeof(*out))||!separate(p->work,sizeof(*p->work),out,sizeof(*out))||
       !separate(p->table,p->reference.bytes,out,sizeof(*out))||
       ((uintptr_t)p&3u)||((uintptr_t)out&3u)||!p->sequence)return false;
    *out=(struct ln_n58_root_action){.kind=p->phase,.sequence=p->sequence,.member=p->member,
        .ordinal=p->ordinal,.physical_bytes=p->physical_bytes};
    for(unsigned k=0;k<32;k++){out->claim[k]=p->claim[k];out->physical_sha256[k]=
        p->phase==LN_N58_ROOT_ACTION_EMPTY?p->erased[k]:p->expected[k];}
    return true;
}
bool ln_n58_recovery_map_publish_observe(struct ln_n58_recovery_map_publish *p,const struct ln_n58_root_event *e){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u))return false;
    if(!separate(p,sizeof(*p),e,sizeof(*e))||!separate(p->work,sizeof(*p->work),e,sizeof(*e))||
       !separate(p->table,p->reference.bytes,e,sizeof(*e))||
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
        unsigned all=(1u<<p->reference.fragments)-1u;
        uint8_t digest[32];hash(p->table,p->reference.bytes,digest);
        if(e->status!=LN_N58_ROOT_OBS_IDLE||p->verified[0]!=all||p->verified[1]!=all||p->verified[2]!=all)
            return fail(p,LN_N58_ROOT_PUB_IO);
        if(!equal(digest,p->reference.sha256,32))return fail(p,LN_N58_ROOT_PUB_DATA);
        p->phase=LN_N58_ROOT_ACTION_DONE;p->active=false;break;
    }
    default:return fail(p,LN_N58_ROOT_PUB_ARGUMENT);
    }
    p->sequence++;return true;
}
