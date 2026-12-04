#include "native_wal_relocate_stage.h"
#include "boot/include/linnet_bytes.h"
enum { READ_SOURCE=1,WRITE_DESTINATION,READ_DESTINATION,DONE,FAILED };
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    return span(a,an)&&span(b,bn)&&((uintptr_t)a+an<=(uintptr_t)b||(uintptr_t)b+bn<=(uintptr_t)a);
}
static void fail(struct ln_n58_relocate_stage *s,int error){s->error=error;s->active=s->complete=false;s->phase=FAILED;}
static bool retained(const struct ln_n58_relocate_stage *s){
    return ln_n58_relocate_plan_valid(s->plan)&&ln_bytes_equal(s->plan_sha256,s->plan->after_sha256,32u);
}
bool ln_n58_relocate_stage_begin(struct ln_n58_relocate_stage *s,const struct ln_n58_relocate_plan *p,
    uint32_t epoch,const uint8_t expected[32],int (*io)(void *,enum ln_n58_relocate_io,uint32_t,unsigned,uint8_t *),void *context){
    if(!span(s,sizeof(*s))||((uintptr_t)s&31u)||s->started||!io||!epoch||epoch==UINT32_MAX||
       !separate(s,sizeof(*s),p,sizeof(*p))||!separate(s,sizeof(*s),expected,32u)||
       !ln_n58_relocate_plan_valid(p)||!separate(s,sizeof(*s),p->fat,sizeof(*p->fat)))return false;
    unsigned zero=0,ff=0;for(unsigned n=0;n<32u;n++){zero|=expected[n];ff|=expected[n]^255u;}
    if(!zero||!ff)return false;
    *s=(struct ln_n58_relocate_stage){.plan=p,.io=io,.context=context,.epoch=epoch,.phase=READ_SOURCE,.started=true,.active=true};
    __builtin_memcpy(s->expected_sha256,expected,32u);__builtin_memcpy(s->plan_sha256,p->after_sha256,32u);
    ln_sha256_init(&s->source_hash);ln_sha256_init(&s->destination_hash);return true;
}
void ln_n58_relocate_stage_cancel(struct ln_n58_relocate_stage *s){if(s&&s->active)s->canceled=true;}
static unsigned batch(const struct ln_n58_relocate_stage *s){
    unsigned remaining=s->plan->count-s->index;
    return remaining>LN_N58_WAL_RUN_PAGES?LN_N58_WAL_RUN_PAGES:remaining;
}
static unsigned hash_bytes(const struct ln_n58_relocate_stage *s,unsigned start,unsigned pages){
    unsigned bytes=s->plan->file.size-start*4096u;
    return bytes>pages*4096u?pages*4096u:bytes;
}
void ln_n58_relocate_stage_poll(struct ln_n58_relocate_stage *s){
    if(!s||!s->active)return;
    /* Never inspect/reuse a pending read/write buffer before its SAME request
     * retires. Input fencing follows the terminal callback before another IO. */
    if(!s->pending){
        if(s->canceled){fail(s,LN_FAT32_STALE);return;}
        if(!retained(s)){fail(s,LN_FAT32_STALE);return;}
    }
    const struct ln_n58_relocate_plan *p=s->plan;
    uint32_t data=(uint32_t)(p->fat->data_start/8u);unsigned pages;uint32_t page;uint8_t *buffer;
    enum ln_n58_relocate_io op=LN_N58_RELOCATE_READ;
    if(s->pending){
        op=(enum ln_n58_relocate_io)s->pending_op;page=s->pending_page;
        pages=s->pending_pages;buffer=s->pending_buffer;
    }else switch(s->phase){
    case READ_SOURCE:
        if(!s->filled)s->batch=batch(s);
        pages=1;page=data+p->source[s->index+s->filled]-2u;buffer=s->payload[s->filled];break;
    case WRITE_DESTINATION:
        pages=s->batch;page=data+p->destination+s->index-2u;buffer=s->payload[0];op=LN_N58_RELOCATE_WRITE;break;
    case READ_DESTINATION:
        pages=batch(s);page=data+p->destination+s->index-2u;buffer=s->payload[0];break;
    default:fail(s,LN_FAT32_ARGUMENT);return;
    }
    int r=s->io(s->context,op,page,pages,buffer);
    if(!r){
        s->pending=true;s->pending_op=op;s->pending_page=page;s->pending_pages=pages;s->pending_buffer=buffer;return;
    }s->pending=false;
    if(r!=1){s->unsafe_latched=r!=-1;fail(s,LN_FAT32_IO);return;}
    if(s->canceled||!retained(s)){fail(s,LN_FAT32_STALE);return;}
    switch(s->phase){
    case READ_SOURCE:
        ln_sha256_update(&s->source_hash,buffer,hash_bytes(s,s->index+s->filled,1u));
        if(++s->filled==s->batch)s->phase=WRITE_DESTINATION;
        return;
    case WRITE_DESTINATION:
        s->index+=s->batch;s->filled=0;
        if(s->index==p->count){
            uint8_t digest[32];ln_sha256_finish(&s->source_hash,digest);
            if(!ln_bytes_equal(digest,s->expected_sha256,32u)){fail(s,LN_FAT32_CORRUPT);return;}
            s->index=0;s->phase=READ_DESTINATION;
        }else s->phase=READ_SOURCE;
        return;
    case READ_DESTINATION:
        ln_sha256_update(&s->destination_hash,buffer,hash_bytes(s,s->index,pages));
        s->index+=pages;s->verified=s->index*4096u;
        if(s->verified>p->file.size)s->verified=p->file.size;
        if(s->index==p->count){
            uint8_t digest[32];ln_sha256_finish(&s->destination_hash,digest);
            if(!ln_bytes_equal(digest,s->expected_sha256,32u)){fail(s,LN_FAT32_CORRUPT);return;}
            s->complete=true;s->active=false;s->phase=DONE;
        }return;
    default:fail(s,LN_FAT32_ARGUMENT);return;
    }
}
