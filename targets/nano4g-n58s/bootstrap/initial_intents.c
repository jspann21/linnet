#include "initial_intents.h"
#include "boot_page.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool fill(const uint8_t *p,unsigned n,uint8_t value){for(unsigned j=0;j<n;j++)if(p[j]!=value)return false;return true;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,p,n);ln_sha256_finish(&hash,out);
}
static bool fail(struct ln_n58_initial_intents *s,unsigned error,bool unsafe){
    s->phase=LN_N58_INTENTS_FENCED;s->error=error;s->unsafe_latched|=unsafe;s->active=false;return false;
}
bool ln_n58_initial_intents_begin(struct ln_n58_initial_intents *s,
    const struct ln_n58_initial_witness *plan,uint32_t epoch,const uint8_t boot[4][32],
    const uint8_t apple[32],unsigned bytes,uint8_t *prefix,unsigned capacity){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||s->started||!epoch||epoch==UINT32_MAX||
       !span(plan,sizeof(*plan))||((uintptr_t)plan&3u)||!ln_n58_initial_witness_valid(plan)||
       plan->mode!=LN_N58_INITIAL_WITNESS_RECLAIM||plan->ce!=3u||
       !bytes||bytes>126u*1536u||(bytes+1535u)/1536u!=plan->apple_prefix_rows||
       capacity<plan->apple_prefix_rows*1536u)return false;
    const void *p[]={s,plan,boot,apple,prefix};
    const unsigned n[]={sizeof(*s),sizeof(*plan),128,32,capacity};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(p[a],n[a],p[b],n[b]))return false;
    if(fill(apple,32,0)||fill(apple,32,255)||!equal(boot[1],boot[2],32)||!equal(boot[2],boot[3],32))return false;
    for(unsigned ce=0;ce<4;ce++)if(fill(boot[ce],32,0)||fill(boot[ce],32,255))return false;
    const uint8_t domain[8]={'L','N','N','4','B','O','T','1'};
    uint8_t fields[16],hash[32];const uint32_t words[]={plan->physical_bytes,128,4,0};
    for(unsigned j=0;j<4;j++)ln_write_le32(fields+4u*j,words[j]);
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);
    ln_sha256_update(&h,fields,16);ln_sha256_update(&h,boot[0],128);ln_sha256_finish(&h,hash);
    if(!equal(hash,plan->binding[LN_N58_WITNESS_BOOT_PREIMAGE],32))return false;
    *s=(struct ln_n58_initial_intents){.plan=*plan,.epoch=epoch,.phase=LN_N58_INTENTS_SOURCE,
        .prefix=prefix,.prefix_bytes=plan->apple_prefix_rows*1536u,.apple_bytes=bytes,.started=true,.active=true};
    for(unsigned j=0;j<128;j++)((uint8_t *)s->boot_sha256)[j]=((const uint8_t *)boot)[j];
    for(unsigned j=0;j<32;j++)s->apple_sha256[j]=apple[j];
    ln_sha256_init(&s->hash);ln_sha256_init(&s->apple_hash);return true;
}
bool ln_n58_initial_intents_retire_begin(struct ln_n58_initial_intents *s,
    struct ln_n58_initial_successor *next,uint32_t epoch){
    if(!separate(s,sizeof(*s),next,sizeof(*next))||
       (((uintptr_t)s|(uintptr_t)next)&3u)||!s->started||s->active||s->unsafe_latched||s->error||
       s->retiring||s->retired||s->phase!=LN_N58_INTENTS_READY||s->member!=1u||s->final_ce!=4u||
       s->index||s->erased_mask!=3u||s->verified_mask!=3u||s->intent_attempts!=3u||
       s->prefix_attempts[0]!=s->plan.apple_prefix_rows||s->prefix_attempts[1]!=s->plan.apple_prefix_rows||
       !epoch||epoch==UINT32_MAX||epoch<=s->epoch||!next->started||next->active||next->unsafe_latched||
       next->error||next->retirement_started||next->phase!=LN_N58_SUCCESSOR_NEEDS_DISCOVERY||
       next->epoch!=s->epoch||next->index!=8u||next->attempts!=8u||next->verified_mask!=255u||
       next->last_read_sequence<=s->last_read_sequence||
       !ln_n58_initial_witness_valid(&s->plan)||!equal(&s->plan,&next->plan,sizeof(s->plan))||
       !separate(s->prefix,s->prefix_bytes,s,sizeof(*s))||
       !separate(s->prefix,s->prefix_bytes,next,sizeof(*next)))return false;
    next->retirement_started=true;
    s->epoch=epoch;s->phase=LN_N58_INTENTS_TARGET;s->member=0;s->index=s->final_ce=0;
    s->erased_mask=s->verified_mask=s->prefix_attempts[0]=s->prefix_attempts[1]=0;
    s->last_read_sequence=next->last_read_sequence;s->retiring=s->active=true;
    return true;
}
static bool raw_expected(struct ln_n58_initial_intents *s,unsigned page,bool intent){
    if(page<s->plan.apple_prefix_rows){
        if(!ln_n58_boot_page_encode(s->prefix+1536u*page,s->encoded,s->plan.physical_bytes))return false;
    }else if(page==s->plan.apple_prefix_rows&&intent){
        if(!ln_n58_initial_witness_encode(&s->plan,s->member,s->logical)||
           !ln_n58_boot_page_encode(s->logical,s->encoded,s->plan.physical_bytes))return false;
    }else for(unsigned j=0;j<s->plan.physical_bytes;j++)s->encoded[j]=255;
    digest(s->encoded,s->plan.physical_bytes,s->encoded_sha256);
    return true;
}
static bool source_same(struct ln_n58_initial_intents *s,const uint8_t *raw,unsigned page){
    uint8_t hash[32];digest(raw,s->plan.physical_bytes,hash);return equal(hash,s->source_sha256[page],32);
}
bool ln_n58_initial_intents_observe(struct ln_n58_initial_intents *s,uint32_t epoch,
    const struct ln_n58_initial_clone_read *r,unsigned count){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    bool batch=(count==2u||count==4u)&&!((uintptr_t)r&3u)&&
        separate(s,sizeof(*s),r,count*sizeof(*r))&&separate(s->prefix,s->prefix_bytes,r,count*sizeof(*r));
    if(batch)for(unsigned j=0;j<count;j++)
        if(r[j].status!=LN_N58_CLONE_READ_IDLE&&r[j].status!=LN_N58_CLONE_READ_FAILED)s->unsafe_latched=true;
    unsigned phase=s->phase,index=s->index,bytes=s->plan.physical_bytes;
    bool prefix=phase==LN_N58_INTENTS_PREFIX||phase==LN_N58_INTENTS_PREFIX_VERIFY;
    bool record=phase==LN_N58_INTENTS_RECORD||phase==LN_N58_INTENTS_RECORD_VERIFY;
    if(!batch||epoch!=s->epoch||s->member>=2u||index>=128u||
       (!prefix&&!record&&phase!=LN_N58_INTENTS_SOURCE&&phase!=LN_N58_INTENTS_TARGET&&
        phase!=LN_N58_INTENTS_FF&&phase!=LN_N58_INTENTS_REBUILT&&phase!=LN_N58_INTENTS_FINAL)||
       count!=(prefix?4u:2u)||!separate(s,sizeof(*s),r,count*sizeof(*r))||((uintptr_t)r&3u)||
       !separate(s->prefix,s->prefix_bytes,r,count*sizeof(*r))||
       (prefix&&index>=s->plan.apple_prefix_rows)||(record&&index!=s->plan.apple_prefix_rows))return fail(s,1,false);
    uint32_t last=s->last_read_sequence;
    for(unsigned j=0;j<count;j++){
        if(r[j].status!=LN_N58_CLONE_READ_IDLE)return fail(s,2,r[j].status!=LN_N58_CLONE_READ_FAILED);
        unsigned ce=(phase==LN_N58_INTENTS_SOURCE|| (prefix&&j<2u))?3u:
            phase==LN_N58_INTENTS_FINAL?s->final_ce:s->member+1u;
        if(r[j].ce!=ce||r[j].row!=index||!r[j].sequence||r[j].sequence==UINT32_MAX||r[j].sequence<=last||
           !separate(s,sizeof(*s),r[j].raw,bytes)||!separate(r,count*sizeof(*r),r[j].raw,bytes)||
           !separate(s->prefix,s->prefix_bytes,r[j].raw,bytes))return fail(s,3,false);
        for(unsigned k=0;k<j;k++)if(!separate(r[j].raw,bytes,r[k].raw,bytes))return fail(s,3,false);
        last=r[j].sequence;
    }
    for(unsigned j=0;j<count;j+=2)if(!equal(r[j].raw,r[j+1u].raw,bytes))return fail(s,4,false);
    s->last_read_sequence=last;const uint8_t *raw=r[count-2u].raw;
    if(phase==LN_N58_INTENTS_SOURCE){
        digest(raw,bytes,s->source_sha256[index]);ln_sha256_update(&s->hash,raw,bytes);
        if(index<s->plan.apple_prefix_rows){
            for(unsigned j=0;j<bytes;j++)s->encoded[j]=raw[j];
            if(ln_n58_boot_page_decode(s->encoded,bytes,false,s->logical)!=0)return fail(s,5,false);
            unsigned at=index*1536u,used=s->apple_bytes-at;if(used>1536u)used=1536u;
            if(!fill(s->logical+used,1536u-used,0))return fail(s,5,false);
            for(unsigned j=0;j<1536u;j++)s->prefix[at+j]=s->logical[j];
            ln_sha256_update(&s->apple_hash,s->logical,used);
        }else if(!fill(raw,bytes,255))return fail(s,5,false);
        if(++s->index==128u){
            uint8_t hash[32];ln_sha256_finish(&s->hash,hash);
            if(!equal(hash,s->boot_sha256[3],32))return fail(s,6,false);
            ln_sha256_finish(&s->apple_hash,hash);if(!equal(hash,s->apple_sha256,32))return fail(s,6,false);
            s->index=0;s->phase=LN_N58_INTENTS_TARGET;ln_sha256_init(&s->hash);
        }return true;
    }
    if(phase==LN_N58_INTENTS_TARGET){
        if(s->retiring){
            if(!raw_expected(s,index,true)||!equal(raw,s->encoded,bytes))return fail(s,7,false);
        }else if(!source_same(s,raw,index))return fail(s,7,false);
        if(++s->index==128u){s->index=0;s->phase=LN_N58_INTENTS_ERASE_READY;}return true;
    }
    if(phase==LN_N58_INTENTS_FF){
        if(!fill(raw,bytes,255))return fail(s,8,false);
        if(++s->index==128u){s->index=0;s->phase=LN_N58_INTENTS_PREFIX;}return true;
    }
    if(prefix){
        if(!source_same(s,r[0].raw,index)||!raw_expected(s,index,false)||!equal(r[0].raw,s->encoded,bytes))
            return fail(s,9,false);
        if(phase==LN_N58_INTENTS_PREFIX){
            if(!fill(raw,bytes,255)||s->prefix_attempts[s->member]!=index)return fail(s,8,false);
            s->prefix_attempts[s->member]++;s->phase=LN_N58_INTENTS_PREFIX_STATUS;
        }else{
            if(!equal(raw,s->encoded,bytes))return fail(s,10,false);
            if(++s->index==s->plan.apple_prefix_rows){s->index=0;s->phase=LN_N58_INTENTS_REBUILT;}
            else s->phase=LN_N58_INTENTS_PREFIX;
        }return true;
    }
    if(phase==LN_N58_INTENTS_REBUILT){
        if(!source_same(s,raw,index))return fail(s,10,false);
        if(++s->index==128u){
            if(s->retiring){
                s->verified_mask|=1u<<s->member;s->index=0;
                if(s->member==0u){s->member=1;s->phase=LN_N58_INTENTS_TARGET;}
                else{s->phase=LN_N58_INTENTS_FINAL;s->final_ce=0;ln_sha256_init(&s->hash);}
            }else{s->index=s->plan.apple_prefix_rows;s->phase=LN_N58_INTENTS_RECORD;}
        }return true;
    }
    if(record){
        unsigned bit=1u<<s->member;
        if(phase==LN_N58_INTENTS_RECORD){
            if(!fill(raw,bytes,255)||(s->intent_attempts&bit)||!(s->erased_mask&bit)||
               !raw_expected(s,index,true))return fail(s,11,false);
            s->intent_attempts|=bit;s->phase=LN_N58_INTENTS_RECORD_STATUS;
        }else{
            if(!raw_expected(s,index,true)||!equal(raw,s->encoded,bytes))return fail(s,10,false);
            s->verified_mask|=bit;s->index=0;
            if(s->member==0){s->member=1;s->phase=LN_N58_INTENTS_TARGET;}
            else {s->phase=LN_N58_INTENTS_FINAL;s->final_ce=0;ln_sha256_init(&s->hash);}
        }return true;
    }
    if(s->final_ce>=4u)return fail(s,1,false);
    if(s->final_ce==1u||s->final_ce==2u){
        unsigned member=s->member;s->member=s->final_ce-1u;
        bool matched=raw_expected(s,index,!s->retiring)&&equal(raw,s->encoded,bytes);s->member=member;
        if(!matched)return fail(s,10,false);
    }else ln_sha256_update(&s->hash,raw,bytes);
    if(++s->index==128u){
        if(s->final_ce==0u||s->final_ce==3u){
            uint8_t hash[32];ln_sha256_finish(&s->hash,hash);
            if(!equal(hash,s->boot_sha256[s->final_ce],32))return fail(s,6,false);
        }
        s->index=0;
        if(++s->final_ce==4u){
            if(s->erased_mask!=3u||s->intent_attempts!=3u||s->verified_mask!=3u)return fail(s,11,false);
            s->phase=LN_N58_INTENTS_READY;s->active=false;s->retired=s->retiring;
        }else ln_sha256_init(&s->hash);
    }return true;
}
bool ln_n58_initial_intents_prepare_erase(struct ln_n58_initial_intents *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    if(epoch!=s->epoch||s->phase!=LN_N58_INTENTS_ERASE_READY||s->member>=2u||
       (s->erased_mask&(1u<<s->member)))return fail(s,1,false);
    s->erased_mask|=1u<<s->member;s->phase=LN_N58_INTENTS_ERASE_STATUS;return true;
}
bool ln_n58_initial_intents_erase_result(struct ln_n58_initial_intents *s,uint32_t epoch,uint32_t status,bool idle){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    if(epoch!=s->epoch||s->phase!=LN_N58_INTENTS_ERASE_STATUS)return fail(s,1,!idle);
    if(status!=1u||!idle)return fail(s,12,!idle);
    s->index=0;s->phase=LN_N58_INTENTS_FF;return true;
}
bool ln_n58_initial_intents_program_result(struct ln_n58_initial_intents *s,uint32_t epoch,uint32_t status,bool idle){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    if(epoch!=s->epoch||(s->phase!=LN_N58_INTENTS_PREFIX_STATUS&&s->phase!=LN_N58_INTENTS_RECORD_STATUS))return fail(s,1,!idle);
    if(status!=1u||!idle)return fail(s,12,!idle);
    s->phase=s->phase==LN_N58_INTENTS_PREFIX_STATUS?LN_N58_INTENTS_PREFIX_VERIFY:LN_N58_INTENTS_RECORD_VERIFY;return true;
}
