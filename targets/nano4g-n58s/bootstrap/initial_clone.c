#include "initial_clone.h"
#include "media_page.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool blank(const uint8_t *p,unsigned bytes){for(unsigned n=0;n<bytes;n++)if(p[n]!=255u)return false;return true;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,p,n);ln_sha256_finish(&hash,out);
}
static bool fail(struct ln_n58_initial_clone *s,unsigned error,bool unsafe){
    s->phase=LN_N58_CLONE_FENCED;s->error=error;s->unsafe_latched|=unsafe;s->active=false;return false;
}
bool ln_n58_initial_clone_begin(struct ln_n58_initial_clone *s,
    const struct ln_n58_initial_witness *p,uint32_t epoch,uint32_t max_usn){
    if(!separate(s,sizeof(*s),p,sizeof(*p))||(((uintptr_t)s|(uintptr_t)p)&3u)||s->started||
       !epoch||epoch==UINT32_MAX||!ln_n58_initial_witness_valid(p)||p->mode!=LN_N58_INITIAL_WITNESS_RECLAIM||
       p->ce!=3u||max_usn<p->closing_sequence||max_usn==UINT32_MAX||max_usn-p->closing_sequence>=0x80000000u)return false;
    *s=(struct ln_n58_initial_clone){.plan=*p,.epoch=epoch,.phase=LN_N58_CLONE_RING_FF,
        .max_usn=max_usn,.started=true,.active=true};
    static const uint8_t domain[8]={'L','N','N','4','S','R','C','1'};
    uint8_t fields[16];const uint32_t words[]={p->ce,p->old_physical,p->physical_bytes,128};
    for(unsigned n=0;n<4;n++)ln_write_le32(fields+4u*n,words[n]);
    ln_sha256_init(&s->source_hash);ln_sha256_update(&s->source_hash,domain,8);
    ln_sha256_update(&s->source_hash,fields,16);return true;
}
static bool reads_valid(struct ln_n58_initial_clone *s,const struct ln_n58_initial_clone_read *r,unsigned count){
    unsigned bytes=s->plan.physical_bytes,observations=count*sizeof(*r);
    if((count!=2u&&count!=4u)||!separate(s,sizeof(*s),r,observations)||((uintptr_t)r&3u))return false;
    uint32_t previous=s->last_read_sequence;
    for(unsigned n=0;n<count;n++){
        if(r[n].status!=LN_N58_CLONE_READ_IDLE){
            s->unsafe_latched|=r[n].status!=LN_N58_CLONE_READ_FAILED;return false;
        }
        if(!r[n].sequence||r[n].sequence==UINT32_MAX||r[n].sequence<=previous||
           !separate(s,sizeof(*s),r[n].raw,bytes)||!separate(r,observations,r[n].raw,bytes))return false;
        for(unsigned j=0;j<n;j++)if(!separate(r[j].raw,bytes,r[n].raw,bytes))return false;
        previous=r[n].sequence;
    }
    s->last_read_sequence=previous;return true;
}
static bool source_same(struct ln_n58_initial_clone *s,const uint8_t *raw){
    uint8_t hash[32];digest(raw,s->plan.physical_bytes,hash);return equal(hash,s->source_page_sha256[s->index],32);
}
static void advance(struct ln_n58_initial_clone *s,unsigned next){
    if(++s->index==128u){s->index=0;s->phase=next;}
}
bool ln_n58_initial_clone_observe(struct ln_n58_initial_clone *s,uint32_t epoch,
    const struct ln_n58_initial_clone_read *r,unsigned count){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    bool batch=(count==2u||count==4u)&&!((uintptr_t)r&3u)&&
        separate(s,sizeof(*s),r,count*sizeof(*r));
    if(batch)for(unsigned n=0;n<count;n++)
        if(r[n].status!=LN_N58_CLONE_READ_IDLE&&r[n].status!=LN_N58_CLONE_READ_FAILED)s->unsafe_latched=true;
    unsigned phase=s->phase,bytes=s->plan.physical_bytes,index=s->index;
    if(!batch||epoch!=s->epoch||index>=128u||
       (phase!=LN_N58_CLONE_RING_FF&&phase!=LN_N58_CLONE_AUDIT&&phase!=LN_N58_CLONE_PREPARE&&
        phase!=LN_N58_CLONE_VERIFY&&phase!=LN_N58_CLONE_FULL_VERIFY)||
       count!=(phase==LN_N58_CLONE_RING_FF?2u:4u))return fail(s,1,false);
    if(!reads_valid(s,r,count))return fail(s,2,s->unsafe_latched);
    unsigned source=s->plan.old_physical*128u+index;
    unsigned destination=(phase==LN_N58_CLONE_RING_FF?
        (s->plan.next_context_row/128u)*128u:s->plan.spare_physical*128u)+index;
    for(unsigned n=0;n<count;n++)if(r[n].ce!=s->plan.ce||
        r[n].row!=(count==4u&&n<2u?source:destination))return fail(s,3,false);
    const uint8_t *target=r[count-2u].raw;
    if(!equal(target,r[count-1u].raw,bytes))return fail(s,4,false);
    if(phase==LN_N58_CLONE_RING_FF){
        if(!blank(target,bytes))return fail(s,5,false);
        advance(s,LN_N58_CLONE_AUDIT);return true;
    }
    if(!equal(r[0].raw,r[1].raw,bytes))return fail(s,4,false);
    if(phase==LN_N58_CLONE_AUDIT){
        if(!blank(target,bytes))return fail(s,5,false);
        for(unsigned n=0;n<bytes;n++)s->scratch[n]=r[0].raw[n];
        uint32_t sequence=ln_read_le32(r[0].raw+4);
        if(ln_n58_media_page_decode(s->scratch,bytes,s->plan.parity_bytes,false,s->decoded)!=0||
           r[0].raw[8]!=255u||(r[0].raw[9]!=0x40u&&r[0].raw[9]!=0x41u)||
           ln_read_le32(r[0].raw)!=s->plan.logical_block*512u+4u*index+s->plan.ce||
           !sequence||sequence>s->plan.closing_sequence||s->max_usn-sequence>=0x80000000u||
           (index==127u&&(r[0].raw[9]!=0x41u||sequence!=s->plan.closing_sequence)))return fail(s,6,false);
        digest(r[0].raw,bytes,s->source_page_sha256[index]);
        uint8_t row[4];ln_write_le32(row,source);ln_sha256_update(&s->source_hash,row,4);
        ln_sha256_update(&s->source_hash,s->source_page_sha256[index],32);
        advance(s,LN_N58_CLONE_PREPARE);
        if(s->phase==LN_N58_CLONE_PREPARE){
            uint8_t hash[32];ln_sha256_finish(&s->source_hash,hash);
            if(!equal(hash,s->plan.binding[LN_N58_WITNESS_SOURCE_PAGES],32))return fail(s,7,false);
        }
        return true;
    }
    if(!source_same(s,r[0].raw))return fail(s,8,false);
    if(phase==LN_N58_CLONE_PREPARE){
        if(!blank(target,bytes)||s->attempts!=index)return fail(s,5,false);
        s->attempts++;s->phase=LN_N58_CLONE_STATUS;return true;
    }
    if(!equal(r[0].raw,target,bytes))return fail(s,9,false);
    if(phase==LN_N58_CLONE_VERIFY){
        s->phase=LN_N58_CLONE_PREPARE;advance(s,LN_N58_CLONE_FULL_VERIFY);
    }else{
        advance(s,LN_N58_CLONE_NEEDS_REINVENTORY);
        if(s->phase==LN_N58_CLONE_NEEDS_REINVENTORY)s->active=false;
    }
    return true;
}
bool ln_n58_initial_clone_program_result(struct ln_n58_initial_clone *s,
    uint32_t epoch,uint32_t status,bool known_idle){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->unsafe_latched)return false;
    if(s->phase!=LN_N58_CLONE_STATUS||epoch!=s->epoch)return fail(s,1,!known_idle);
    if(!known_idle||status!=1u)return fail(s,10,!known_idle);
    s->phase=LN_N58_CLONE_VERIFY;return true;
}
