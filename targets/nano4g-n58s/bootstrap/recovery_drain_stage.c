#include "recovery_drain_stage.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);}
static void hash(const void *p,unsigned n,uint8_t out[32]){struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);}
static bool eq(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool identity(const uint8_t *p){unsigned z=0,f=0;for(unsigned n=0;n<32;n++){z+=p[n]==0;f+=p[n]==255;}return z!=32&&f!=32;}
static bool ff(const uint8_t *p,unsigned n){for(unsigned j=0;j<n;j++)if(p[j]!=255)return false;return true;}
static bool valid(const struct ln_n58_drain_stage_plan *p){
 if(!span(p,sizeof(*p))||((uintptr_t)p&3u)||(p->physical_bytes!=4224u&&p->physical_bytes!=4314u)||
    (p->blocks!=4096u&&p->blocks!=8192u)||!identity(p->plan_sha256)||!identity(p->encoded_sha256)||
    !((p->targets==1&&p->pages==8)||(p->targets==4&&p->pages==13)))return false;
 for(unsigned n=0;n<4;n++){
  if(n>=p->targets){if(p->target[n].ce||p->target[n].block)return false;continue;}
  if(p->target[n].ce>=4||!p->target[n].block||p->target[n].block>=p->blocks)return false;
  if(n&&p->target[n].ce<=p->target[n-1].ce)return false;
 }
 for(unsigned n=0;n<LN_N58_DRAIN_STAGE_PAGES;n++){
  if(n>=p->pages){if(p->page[n].ce||p->page[n].row)return false;continue;}
  unsigned target=p->targets==1?0:n%4,offset=p->targets==1?n:n/4;
  if(p->page[n].ce!=p->target[target].ce||p->page[n].row!=p->target[target].block*128u+offset)return false;
 }
 return true;
}
static bool failure(struct ln_n58_drain_stage *s,unsigned e,bool unsafe){
 s->phase=LN_N58_DST_FAILED;s->error=e;s->active=false;s->unsafe_latched|=unsafe;
 if(unsafe){s->writer->unsafe_latched=true;s->writer->source->unsafe_latched=true;}
 else{s->writer->active=false;s->writer->source->active=false;}return true;
}
static bool result(struct ln_n58_drain_stage *s,enum ln_n58_recovery_read_result r,unsigned e){
 if(r==LN_N58_RECOVERY_READ_IDLE)return true;
 failure(s,e,r!=LN_N58_RECOVERY_READ_FAILED);return false;
}
bool ln_n58_drain_stage_begin(struct ln_n58_drain_stage *s,const struct ln_n58_drain_stage_plan *p,
 const uint8_t *encoded,struct ln_n58_wal_writer *writer,struct ln_n58_drain_stage_work *w,
 bool can_rebuild,uint32_t now,uint32_t timeout){
 if(!valid(p)||!span(s,sizeof(*s))||((uintptr_t)s&3u)||s->started||
    !span(writer,sizeof(*writer))||((uintptr_t)writer&3u)||!span(writer->source,sizeof(*writer->source))||
    !writer->source->read||!writer->program||!writer->erase||!writer->idle||!writer->frozen||
    writer->active||writer->unsafe_latched||writer->source->active||writer->source->unsafe_latched||
    !writer->source->epoch||writer->consumed_epoch>=writer->source->epoch||!timeout||timeout>=0x80000000u)return false;
 const void *a[]={s,p,encoded,writer,writer->source,w};unsigned bytes=p->pages*p->physical_bytes;
 const unsigned n[]={sizeof(*s),sizeof(*p),bytes,sizeof(*writer),sizeof(*writer->source),sizeof(*w)};
 for(unsigned i=0;i<6;i++){
  if(!span(a[i],n[i]))return false;
  for(unsigned j=0;j<i;j++)if(!separate(a[i],n[i],a[j],n[j]))return false;
 }
 if((uintptr_t)w&31u)return false;
 uint8_t digest[32];hash(encoded,bytes,digest);if(!eq(digest,p->encoded_sha256,32))return false;
 *s=(struct ln_n58_drain_stage){.plan=p,.encoded=encoded,.writer=writer,.work=w,
    .epoch=writer->source->epoch,.phase=LN_N58_DST_SCAN,.deadline=now+timeout,
    .started=true,.active=true,.can_rebuild=can_rebuild,.all_exact=true};
 hash(p,sizeof(*p),s->descriptor_sha256);writer->consumed_epoch=s->epoch;
 writer->active=writer->source->active=true;return true;
}
static unsigned expected(const struct ln_n58_drain_stage *s,unsigned ce,unsigned row){
 for(unsigned n=0;n<s->plan->pages;n++)if(s->plan->page[n].ce==ce&&s->plan->page[n].row==row)return n;
 return UINT32_MAX;
}
bool ln_n58_drain_stage_poll(struct ln_n58_drain_stage *s,uint32_t now){
 if(!s||!s->active)return false;
 if((int32_t)(now-s->deadline)>=0)return failure(s,1,false);
 if(s->writer->unsafe_latched||s->writer->source->unsafe_latched)return failure(s,2,true);
 if(s->epoch!=s->writer->source->epoch||s->writer->consumed_epoch!=s->epoch||!s->writer->frozen||!s->writer->active||!s->writer->source->active)return failure(s,3,true);
 uint8_t digest[32];hash(s->plan,sizeof(*s->plan),digest);
 if(!eq(digest,s->descriptor_sha256,32))return failure(s,4,false);
 const struct ln_n58_drain_stage_plan *p=s->plan;unsigned bytes=p->physical_bytes;
 hash(s->encoded,p->pages*bytes,digest);if(!eq(digest,p->encoded_sha256,32))return failure(s,5,false);
 struct ln_n58_recovery_source *src=s->writer->source;enum ln_n58_recovery_read_result r;
 if(s->phase==LN_N58_DST_SCAN||s->phase==LN_N58_DST_BLANK){
  unsigned ce=p->target[s->target].ce,row=p->target[s->target].block*128u+s->page;
  r=src->read(src->context,ce,row,s->work->raw,bytes);if(!result(s,r,6))return true;
  if(s->phase==LN_N58_DST_SCAN){
   unsigned e=expected(s,ce,row);bool exact=e==UINT32_MAX?ff(s->work->raw,bytes):eq(s->work->raw,s->encoded+e*bytes,bytes);
   s->all_exact&=exact;
   /* First full pass scans each block, the second repeats independently. */
  }else if(!ff(s->work->raw,bytes))return failure(s,7,false);
  if(++s->page==128u){s->page=0;if(++s->target==p->targets){
    s->target=0;
    if(s->phase==LN_N58_DST_BLANK)s->phase=LN_N58_DST_EMPTY;
    else if(++s->record==2u){s->record=0;
      if(s->all_exact){s->adopted=true;s->phase=LN_N58_DST_IDLE;}
      else if(s->can_rebuild)s->phase=LN_N58_DST_ERASE;
      else return failure(s,8,false);
    }
  }}return true;
 }
 if(s->phase==LN_N58_DST_ERASE){
  r=s->writer->erase(src->context,p->target[s->target].ce,p->target[s->target].block);
  if(!result(s,r,9))return true;
  if(++s->target==p->targets){s->target=0;s->phase=LN_N58_DST_BLANK;}return true;
 }
 if(s->phase==LN_N58_DST_EMPTY){
  r=src->read(src->context,p->page[s->record].ce,p->page[s->record].row,s->work->raw,bytes);
  if(!result(s,r,15))return true;
  if(!ff(s->work->raw,bytes))return failure(s,16,false);
  s->phase=LN_N58_DST_PROGRAM;return true;
 }
 if(s->phase==LN_N58_DST_PROGRAM){
  r=s->writer->program(src->context,p->page[s->record].ce,p->page[s->record].row,s->encoded+s->record*bytes,bytes);
  if(!result(s,r,10))return true;s->phase=LN_N58_DST_VERIFY;return true;
 }
 if(s->phase==LN_N58_DST_VERIFY||s->phase==LN_N58_DST_REVERIFY){
  r=src->read(src->context,p->page[s->record].ce,p->page[s->record].row,s->work->raw,bytes);
  if(!result(s,r,11))return true;
  if(!eq(s->work->raw,s->encoded+s->record*bytes,bytes))return failure(s,12,false);
  if(s->phase==LN_N58_DST_VERIFY)s->phase=LN_N58_DST_REVERIFY;
  else if(++s->record==p->pages)s->phase=LN_N58_DST_IDLE;
  else s->phase=LN_N58_DST_EMPTY;
  return true;
 }
 if(s->phase==LN_N58_DST_IDLE){
  r=s->writer->idle(src->context);if(!result(s,r,13))return true;
  s->phase=LN_N58_DST_DONE;s->active=false;s->complete=true;
  s->writer->active=s->writer->source->active=false;return true;
 }
 return failure(s,14,false);
}
