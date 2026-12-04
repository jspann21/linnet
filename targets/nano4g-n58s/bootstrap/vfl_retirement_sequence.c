#include "vfl_retirement_sequence.h"
#include <stddef.h>
static unsigned u16(const uint8_t *p){return p[0]|((unsigned)p[1]<<8);}
static uint32_t u32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool disjoint(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
bool ln_n58_vfl_retirement_sequence_prepare(
    const struct ln_n58_vfl_sequence_source *source,
    const struct ln_n58_factory_bbt *factory,const uint16_t *controls,
    const struct ln_n58_vfl_retirement_target *target,unsigned count,
    struct ln_n58_vfl_retirement_sequence *out){
    if(!count||count>LN_N58_VFL_RETIREMENT_MAX||!span(out,sizeof(*out))||((uintptr_t)out&3u))return false;
    const void *p[]={source,factory,controls,target};
    const unsigned sizes[]={4u*sizeof(*source),4u*sizeof(*factory),6u,count*sizeof(*target)};
    for(unsigned n=0;n<4;n++){
        if(!span(p[n],sizes[n])||!disjoint(p[n],sizes[n],out,sizeof(*out)))return false;
        for(unsigned j=0;j<n;j++)if(!disjoint(p[n],sizes[n],p[j],sizes[j]))return false;
    }
    if(((uintptr_t)source&3u)||((uintptr_t)factory&3u)||((uintptr_t)controls&1u)||((uintptr_t)target&3u))return false;
    out->count=0;
    for(unsigned n=0;n<count;n++){
        if(target[n].ce>=4u||!target[n].virtual_block||!target[n].failed_physical)return false;
        if(n&&(target[n].ce<target[n-1].ce||
            (target[n].ce==target[n-1].ce&&target[n].virtual_block<=target[n-1].virtual_block)))return false;
        for(unsigned j=0;j<n;j++)if(target[n].ce==target[j].ce&&target[n].failed_physical==target[j].failed_physical)return false;
    }
    const uint8_t *data[4],*meta[4];uint32_t row[4],maximum=0;
    for(unsigned ce=0;ce<4;ce++){
        data[ce]=source[ce].data;meta[ce]=source[ce].metadata;row[ce]=source[ce].row;
        if(factory[ce].blocks!=factory[0].blocks||!u32(data[ce])||u32(data[ce])==UINT32_MAX)return false;
        if(u32(data[ce])>maximum)maximum=u32(data[ce]);
    }
    unsigned seen=0;
    for(unsigned n=0;n<count;n++){
        unsigned ce=target[n].ce,active=u16(data[ce]+12),used=u16(data[ce]+14);
        struct ln_n58_vfl_retirement_step *step=out->step+n;
        step->ce=ce;
        step->change=(struct ln_n58_vfl_change){
            .blocks=factory[ce].blocks,.source_row=row[ce],.global_counter=maximum,
            .virtual_block=target[n].virtual_block,.failed_physical=target[n].failed_physical,
            .spare_slot=u16(data[ce]+22),.destination_ring=(seen&(1u<<ce))?active:(active+1u)%4u,
            .destination_page=(seen&(1u<<ce))?used:0u};
        for(unsigned j=0;j<3;j++)step->change.controls[j]=controls[j];
        if(!ln_n58_vfl_prepare_remap(data[ce],meta[ce],factory+ce,&step->change,&step->prepared))return false;
        for(unsigned j=0;j<count;j++)if(target[j].ce==ce&&target[j].failed_physical==step->prepared.replacement_physical)return false;
        if(step->prepared.erase_required!=((seen&(1u<<ce))?0u:1u))return false;
        seen|=1u<<ce;
        data[ce]=step->prepared.data;meta[ce]=step->prepared.metadata;row[ce]=step->prepared.destination_row;
        maximum=u32(data[ce]);
    }
    out->count=count;return true;
}
