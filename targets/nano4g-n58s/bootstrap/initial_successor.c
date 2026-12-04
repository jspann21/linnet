#include "initial_successor.h"
#include "media_page.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool blank(const uint8_t *p,unsigned n){for(unsigned j=0;j<n;j++)if(p[j]!=255u)return false;return true;}
static void encoded_digest(const struct ln_n58_initial_successor *s,uint8_t out[32]){
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,s->encoded,s->plan.physical_bytes);
    ln_sha256_finish(&hash,out);
}
static bool encoded_valid(const struct ln_n58_initial_successor *s){
    uint8_t digest[32];encoded_digest(s,digest);return equal(digest,s->encoded_sha256,32);
}
static bool fail(struct ln_n58_initial_successor *s,unsigned error,bool unsafe){
    s->phase=LN_N58_SUCCESSOR_FENCED;s->error=error;s->unsafe_latched|=unsafe;s->active=false;return false;
}
bool ln_n58_initial_successor_begin(struct ln_n58_initial_successor *s,
    struct ln_n58_initial_clone *clone,const struct ln_n58_vfl_prepared *next,uint32_t epoch){
    if(!separate(s,sizeof(*s),clone,sizeof(*clone))||!separate(s,sizeof(*s),next,sizeof(*next))||
       !separate(clone,sizeof(*clone),next,sizeof(*next))||
       (((uintptr_t)s|(uintptr_t)clone|(uintptr_t)next)&3u)||s->started||
       !epoch||epoch==UINT32_MAX||epoch!=clone->epoch||!clone->started||clone->active||
       clone->unsafe_latched||clone->error||clone->successor_started||clone->phase!=LN_N58_CLONE_NEEDS_REINVENTORY||
       clone->index||clone->attempts!=128u||!ln_n58_initial_witness_valid(&clone->plan)||
       clone->plan.mode!=LN_N58_INITIAL_WITNESS_RECLAIM||clone->plan.ce!=3u||
       !ln_n58_vfl_prepared_valid(next)||next->erase_required!=1u||
       next->source_row!=clone->plan.old_context_row||next->destination_row!=clone->plan.next_context_row||
       next->failed_physical!=clone->plan.old_physical||next->replacement_physical!=clone->plan.spare_physical||
       next->metadata[8]||next->metadata[9]!=0x80u||
       ln_read_le32(next->metadata)!=ln_read_le32(next->data+4))return false;
    struct ln_sha256 hash;uint8_t digest[32],row[4];ln_write_le32(row,next->destination_row);
    ln_sha256_init(&hash);ln_sha256_update(&hash,next->data,4096);
    ln_sha256_update(&hash,next->metadata,10);ln_sha256_update(&hash,row,4);ln_sha256_finish(&hash,digest);
    if(!equal(digest,clone->plan.binding[LN_N58_WITNESS_NEXT_VFL],32))return false;
    clone->successor_started=true;
    *s=(struct ln_n58_initial_successor){.plan=clone->plan,.epoch=epoch,.phase=LN_N58_SUCCESSOR_PREPARE,
        .last_read_sequence=clone->last_read_sequence,.started=true,.active=true};
    if(!ln_n58_media_page_encode(next->data,next->metadata,s->plan.parity_bytes,s->encoded,s->plan.physical_bytes))
        return fail(s,1,false);
    encoded_digest(s,s->encoded_sha256);
    return true;
}
bool ln_n58_initial_successor_observe(struct ln_n58_initial_successor *s,uint32_t epoch,
    const struct ln_n58_initial_clone_read *r,unsigned count){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    bool batch=(count==2u||count==4u)&&!((uintptr_t)r&3u)&&
        separate(s,sizeof(*s),r,count*sizeof(*r));
    if(batch)for(unsigned n=0;n<count;n++)
        if(r[n].status!=LN_N58_CLONE_READ_IDLE&&r[n].status!=LN_N58_CLONE_READ_FAILED)s->unsafe_latched=true;
    if(!batch||epoch!=s->epoch||s->index>=8u||count!=2u||
       (s->phase!=LN_N58_SUCCESSOR_PREPARE&&s->phase!=LN_N58_SUCCESSOR_VERIFY)||
       !separate(s,sizeof(*s),r,2u*sizeof(*r))||((uintptr_t)r&3u))return fail(s,2,false);
    uint32_t previous=s->last_read_sequence;unsigned bytes=s->plan.physical_bytes;
    for(unsigned n=0;n<2;n++){
        if(r[n].status!=LN_N58_CLONE_READ_IDLE)
            return fail(s,3,r[n].status!=LN_N58_CLONE_READ_FAILED);
        if(r[n].ce!=s->plan.ce||r[n].row!=s->plan.next_context_row+s->index||
           !r[n].sequence||r[n].sequence==UINT32_MAX||r[n].sequence<=previous||
           !separate(s,sizeof(*s),r[n].raw,bytes)||!separate(r,2u*sizeof(*r),r[n].raw,bytes))return fail(s,4,false);
        previous=r[n].sequence;
    }
    if(!separate(r[0].raw,bytes,r[1].raw,bytes)||!equal(r[0].raw,r[1].raw,bytes))return fail(s,5,false);
    s->last_read_sequence=previous;
    if(s->phase==LN_N58_SUCCESSOR_PREPARE){
        if(!blank(r[0].raw,bytes)||s->attempts!=s->index||s->verified_mask!=(1u<<s->index)-1u||!encoded_valid(s))
            return fail(s,6,false);
        s->attempts++;s->phase=LN_N58_SUCCESSOR_STATUS;return true;
    }
    if(!encoded_valid(s)||!equal(r[0].raw,s->encoded,bytes))return fail(s,7,false);
    s->verified_mask|=1u<<s->index;s->index++;
    if(s->index==8u){s->phase=LN_N58_SUCCESSOR_NEEDS_DISCOVERY;s->active=false;}
    else s->phase=LN_N58_SUCCESSOR_PREPARE;
    return true;
}
bool ln_n58_initial_successor_program_result(struct ln_n58_initial_successor *s,
    uint32_t epoch,uint32_t status,bool known_idle){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    if(epoch!=s->epoch||s->phase!=LN_N58_SUCCESSOR_STATUS)return fail(s,2,!known_idle);
    if(status!=1u||!known_idle)return fail(s,8,!known_idle);
    s->phase=LN_N58_SUCCESSOR_VERIFY;return true;
}
