/* Original finite read-only free-block audit. All address bounds come from
 * discovery and reconciled ownership. No BCH correction may turn a programmed
 * or damaged raw page into erased-page evidence. */
#include "free_audit.h"
static bool overlap(uintptr_t a,uint32_t n,uintptr_t b,uint32_t m){
    return n-1u>UINT32_MAX-a||m-1u>UINT32_MAX-b||(a<=b?b-a<n:a-b<m);
}
static bool refuse(struct ln_n58_free_audit *s,uint32_t error){s->phase=3;s->error=error;return false;}
bool ln_n58_free_audit_begin(struct ln_n58_free_audit *s,const struct ln_n58_free_audit_plan *p){
    if(!s||!p||overlap((uintptr_t)s,sizeof(*s),(uintptr_t)p,sizeof(*p)))return false;
    *s=(struct ln_n58_free_audit){0};
    if(!p->epoch||!p->source_seal||(p->chip_count!=2&&p->chip_count!=4)||
       (p->physical_blocks!=4096&&p->physical_blocks!=8192)||
       (p->physical_bytes!=4224&&p->physical_bytes!=4314)||!p->count||p->count>20)
        return refuse(s,1);
    for(unsigned n=0;n<p->count;n++){
        if(!p->virtual_blocks[n]||p->virtual_blocks[n]>=p->physical_blocks)return refuse(s,2);
        for(unsigned m=0;m<n;m++)if(p->virtual_blocks[m]==p->virtual_blocks[n])return refuse(s,2);
        for(unsigned ce=0;ce<4;ce++){
            unsigned block=p->physical[n][ce];
            if(ce>=p->chip_count){if(block)return refuse(s,2);continue;}
            if(!block||block>=p->physical_blocks)return refuse(s,2);
            for(unsigned m=0;m<n;m++)if(block==p->physical[m][ce])return refuse(s,2);
        }
    }
    s->plan=*p;s->phase=1;s->first_bad_block=s->first_bad_page=UINT32_MAX;return true;
}
bool ln_n58_free_audit_next(const struct ln_n58_free_audit *s,unsigned *ce,unsigned *row){
    if(!s||!ce||!row||ce==row||s->phase!=1||s->block>=s->plan.count)return false;
    unsigned bank=s->page%s->plan.chip_count;
    *ce=bank;*row=(unsigned)s->plan.physical[s->block][bank]*128u+s->page/s->plan.chip_count;
    return true;
}
bool ln_n58_free_audit_page(struct ln_n58_free_audit *s,unsigned ce,unsigned row,uint32_t status,const uint8_t *raw){
    unsigned expected_ce,expected_row;
    if(!s||s->phase!=1)return false;
    if(!ln_n58_free_audit_next(s,&expected_ce,&expected_row)||ce!=expected_ce||row!=expected_row)
        return refuse(s,3);
    uint32_t mask=1u<<s->block;
    if(status!=1||!raw){
        s->failed_mask|=mask;
        if(s->first_bad_block==UINT32_MAX){s->first_bad_block=s->block;s->first_bad_page=s->page;s->first_status=status;}
    }else{
        if(overlap((uintptr_t)s,sizeof(*s),(uintptr_t)raw,s->plan.physical_bytes))return refuse(s,4);
        for(unsigned n=0;n<s->plan.physical_bytes;n++)if(raw[n]!=255){
            s->nonblank_mask|=mask;
            if(s->first_bad_block==UINT32_MAX){s->first_bad_block=s->block;s->first_bad_page=s->page;s->first_status=1;}
            break;
        }
    }
    s->observed++;
    if(++s->page==128u*s->plan.chip_count){
        if(!((s->nonblank_mask|s->failed_mask)&mask))s->erased_mask|=mask;
        s->page=0;if(++s->block==s->plan.count)s->phase=2;
    }
    return true;
}
void ln_n58_free_audit_status(const struct ln_n58_free_audit *s,uint32_t out[14]){
    if(!s||!out)return;
    const uint32_t v[]={s->phase,s->error,s->plan.epoch,s->plan.source_seal,s->plan.count,
        s->observed,s->plan.count*128u*s->plan.chip_count,s->erased_mask,s->nonblank_mask,
        s->failed_mask,s->first_bad_block,s->first_bad_page,s->first_status,0};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
