#include "journal_plan.h"
bool ln_n58_journal_plan_map(unsigned capacity,const uint32_t *free_pages,uint64_t epoch,
    unsigned torn_per_record,unsigned fragments,unsigned prepend,bool publication,
    struct ln_n58_journal_plan *out){
    uintptr_t p=(uintptr_t)free_pages,q=(uintptr_t)out;
    if(!p||!q||p>UINTPTR_MAX-12u||q>UINTPTR_MAX-sizeof(*out)||(p&3u)||(q&3u)||
       !(p+12u<=q||q+sizeof(*out)<=p))return false;
    *out=(struct ln_n58_journal_plan){0};
    unsigned epochs=6u+(publication?1u:0u),cost=torn_per_record+1u;
    if(capacity<8u||capacity>126u||torn_per_record>125u||fragments>125u||prepend>125u||
       (prepend&&(!publication||prepend!=fragments))||!epoch||
       epoch>UINT64_MAX-1u-epochs)return false;
    unsigned publication_pages=(prepend+(publication?1u:0u))*cost;
    unsigned victim_pages=(fragments+2u)*cost;
    if(capacity<victim_pages)return false;
    struct ln_n58_journal_plan plan={.record_attempts=cost,.publication_epochs=epochs};
    for(unsigned n=0;n<3;n++){
        if(free_pages[n]>capacity||free_pages[n]<publication_pages)return false;
        plan.remaining[n]=free_pages[n]-publication_pages;plan.victim[n]=n;
    }
    /* Least remaining space is reclaimed first. Equal-capacity logs admit a
     * full rotation iff this order does; no erase of a second pending victim
     * is implied. Every individual GC must still close all three members. */
    for(unsigned n=0;n<3;n++)for(unsigned m=n+1;m<3;m++)
        if(plan.remaining[plan.victim[m]]<plan.remaining[plan.victim[n]]){
            unsigned tmp=plan.victim[n];plan.victim[n]=plan.victim[m];plan.victim[m]=tmp;
        }
    for(unsigned n=0;n<3;n++){
        unsigned victim=plan.victim[n];
        for(unsigned m=0;m<3;m++)if(m!=victim){
            if(plan.remaining[m]<2u*cost)return false;
            plan.remaining[m]-=2u*cost;
        }
        plan.remaining[victim]=capacity-victim_pages;
    }
    *out=plan;return true;
}
bool ln_n58_journal_plan(unsigned capacity,const uint32_t *free_pages,uint64_t epoch,
    unsigned torn_per_record,bool publication,struct ln_n58_journal_plan *out){
    return ln_n58_journal_plan_map(capacity,free_pages,epoch,torn_per_record,0,0,publication,out);
}
