#include "initial_witness_scan.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool fail(struct ln_n58_initial_witness_scan *s,unsigned error){
    s->error=error;s->active=false;
    s->result=s->unsafe_latched?LN_N58_WITNESS_INVENTORY_UNSAFE:LN_N58_WITNESS_INVENTORY_UNKNOWN;
    return false;
}
bool ln_n58_initial_witness_scan_begin(struct ln_n58_initial_witness_scan *s,uint32_t epoch,unsigned rows){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||s->started||!epoch||epoch==UINT32_MAX||rows<2u||rows>126u)return false;
    *s=(struct ln_n58_initial_witness_scan){.epoch=epoch,.prefix_rows=rows,.capacity=128u-rows,.started=true,.active=true};
    return true;
}
bool ln_n58_initial_witness_scan_page(struct ln_n58_initial_witness_scan *s,uint32_t epoch,
    unsigned ce,unsigned page,enum ln_n58_initial_witness_page status,const uint8_t *frame){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->unsafe_latched)return false;
    if(epoch!=s->epoch||!s->capacity||s->capacity>126u||s->next>=3u*s->capacity||
       ce!=1u+s->next/s->capacity||page!=s->prefix_rows+s->next%s->capacity||
       status<LN_N58_WITNESS_PAGE_FF||status>LN_N58_WITNESS_PAGE_UNSAFE)return fail(s,1);
    if(status==LN_N58_WITNESS_PAGE_UNSAFE){s->unsafe_latched=true;return fail(s,2);}
    if(status==LN_N58_WITNESS_PAGE_PRISTINE||status==LN_N58_WITNESS_PAGE_CORRECTED){
        if(!separate(s,sizeof(*s),frame,1536))return fail(s,3);
        struct ln_n58_initial_witness intent;
        bool witness=ce<3u&&page==s->prefix_rows&&ln_n58_initial_witness_decode(frame,ce-1u,&intent);
        if(witness){
            if(intent.apple_prefix_rows!=s->prefix_rows)s->mismatch=true;
            if(s->intent_mask&&!ln_bytes_equal(frame+32,s->intent_sha256,32))s->mismatch=true;
            if(!s->intent_mask){s->intent=intent;for(unsigned n=0;n<32;n++)s->intent_sha256[n]=frame[32+n];}
            s->intent_mask|=1u<<(ce-1u);
        }else if(ln_n58_recovery_root_frame_record(frame,ce-1u,&s->root,s->projection)){
            s->root_mask|=1u<<(ce-1u);
        }else s->unknown_mask|=1u<<(ce-1u);
        if(status==LN_N58_WITNESS_PAGE_CORRECTED)s->corrected_mask|=1u<<(ce-1u);
    }else{
        if(frame)return fail(s,3);
        if(status!=LN_N58_WITNESS_PAGE_FF)s->unknown_mask|=1u<<(ce-1u);
    }
    s->next++;return true;
}
bool ln_n58_initial_witness_scan_finish(struct ln_n58_initial_witness_scan *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->unsafe_latched)return false;
    if(epoch!=s->epoch||!s->capacity||s->capacity>126u||s->next!=3u*s->capacity)return fail(s,4);
    s->active=false;s->complete=true;
    s->result=s->mismatch||(s->intent_mask&&s->root_mask)?LN_N58_WITNESS_INVENTORY_CONTRADICTORY:
        s->unknown_mask||s->corrected_mask?LN_N58_WITNESS_INVENTORY_UNKNOWN:
        s->intent_mask?LN_N58_WITNESS_INVENTORY_INTENT:
        s->root_mask?LN_N58_WITNESS_INVENTORY_ROOT:LN_N58_WITNESS_INVENTORY_EMPTY;
    return true;
}
