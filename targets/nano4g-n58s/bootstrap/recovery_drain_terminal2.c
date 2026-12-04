#include "recovery_drain_terminal2.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);}
static bool eq(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool ff(const uint8_t *p,unsigned n){for(unsigned i=0;i<n;i++)if(p[i]!=255)return false;return true;}
static void hash(const uint8_t *p,unsigned n,uint8_t out[32]){struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);}
static bool matches(const uint8_t *p,unsigned n,const uint8_t *expected){uint8_t d[32];hash(p,n,d);return eq(d,expected,32);}
static bool fail(struct ln_n58_drain_terminal2_work *w,unsigned e){w->error=e;return false;}

_Static_assert(sizeof(struct ln_n58_vfl_retirement_step)==4188u,"ARM sequence layout changed");
static bool make(const struct ln_n58_drain_plan_view *v,struct ln_n58_drain_terminal2_work *w,uint8_t *records,uint8_t *t){
 const struct ln_n58_drain_plan_work *p=v->work;const struct ln_n58_wal_baseline *b=&p->baseline;
 if(!ln_n58_drain_legacy_build(v,&w->layout,&w->legacy,records))return fail(w,7);
 unsigned count=0;
 for(unsigned unit=0;unit<80;unit++)if((p->lease.retired[unit>>3]>>(unit&7u))&1u){
  if(unit>=p->policy.units||count>=LN_N58_VFL_RETIREMENT_MAX)return fail(w,6);
  const struct ln_n58_wal_unit *u=p->policy.unit+unit;unsigned found=0,vb=0;
  for(unsigned n=0;n<ln_read_le32(v->init+60);n++){
   const uint8_t *entry=v->init+512+8*n;
   if(entry[5]==LN_N58_CONTEXT_METADATA&&entry[4]==u->ce&&ln_read_le16(entry)==u->block){found++;vb=ln_read_le16(entry+2);}
  }
  uint16_t physical;
  if(found!=1u||u->ce>=4u||!ln_n58_wal_baseline_physical(b,u->ce,vb,&physical)||physical!=u->block)return fail(w,8);
  w->target[count++]=(struct ln_n58_vfl_retirement_target){u->ce,vb,u->block};
 }
 for(unsigned n=0;n<count;n++)for(unsigned j=0;j<n;j++){
  struct ln_n58_vfl_retirement_target *a=w->target+n,*btarget=w->target+j;
  if(a->ce<btarget->ce||(a->ce==btarget->ce&&a->virtual_block<btarget->virtual_block)){
   struct ln_n58_vfl_retirement_target temporary=*a;*a=*btarget;*btarget=temporary;
  }
 }
 uint16_t controls[3];
 for(unsigned n=0;n<3;n++)controls[n]=ln_read_le16(b->wire+72+2*n);
 for(unsigned ce=0;ce<4;ce++){
  const uint8_t *input=b->section[1]+ce*4112u;
  for(unsigned n=0;n<4096;n++)w->sequence_source[ce].data[n]=input[n];
  for(unsigned n=0;n<10;n++)w->sequence_source[ce].metadata[n]=input[4096+n];
  w->sequence_source[ce].reserved[0]=w->sequence_source[ce].reserved[1]=0;
  w->sequence_source[ce].row=ln_read_le32(input+4106);
  for(unsigned n=0;n<32;n++)w->vfl_sha256[ce][n]=v->init[208+ce*32+n];
 }
 w->sequence.count=0;
 if(count&&!ln_n58_vfl_retirement_sequence_prepare(
        w->sequence_source,b->work->factory,controls,w->target,count,&w->sequence))return fail(w,9);
 for(unsigned n=0;n<count;n++){
  const struct ln_n58_vfl_retirement_step *s=w->sequence.step+n;
  uint8_t row[4];
  ln_write_le32(row,s->prepared.destination_row);
  struct ln_sha256 h;
  ln_sha256_init(&h);
  ln_sha256_update(&h,s->prepared.data,4096);
  ln_sha256_update(&h,s->prepared.metadata,10);
  ln_sha256_update(&h,row,sizeof row);
  ln_sha256_finish(&h,w->vfl_sha256[s->ce]);
 }
 hash(records+12u*4112u,4096,w->context_sha256);
 for(unsigned n=0;n<512;n++)t[n]=255;
 static const uint8_t magic[8]={'L','N','N','4','D','T','R','2'};
 for(unsigned n=0;n<8;n++)t[n]=magic[n];ln_write_le32(t+8,2);ln_write_le32(t+12,512);
 const struct ln_n58_drain_legacy_layout *l=&w->layout;
 for(unsigned n=0;n<32;n++){t[16+n]=l->old_sha256[n];t[48+n]=l->current_sha256[n];t[244+n]=p->root.recovery_sha256[n];}
 for(unsigned n=0;n<64;n++)t[80+n]=l->difference[n];
 const uint32_t fields[]={l->control_block,l->control_usn,l->r_logical,l->old_block,l->old_sequence,l->current_block,l->log_block,l->log_sequence};
 for(unsigned n=0;n<8;n++)ln_write_le32(t+144+4*n,fields[n]);
 ln_write_le32(t+176,count);
 hash((const uint8_t *)&w->sequence,4u+count*sizeof(w->sequence.step[0]),t+180);
 hash(records,LN_N58_DRAIN_LEGACY_BYTES,t+212);
 for(unsigned n=0;n<10;n++)t[276+n]=p->lease.retired[n];
 ln_write_le32(t+508,ln_crc32(t,508));return true;
}
bool ln_n58_drain_terminal2_prepare(const struct ln_n58_drain_plan_view *v,
 const struct ln_n58_drain_legacy_layout *l,struct ln_n58_drain_terminal2_work *w,uint8_t *t,uint8_t *records){
 if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->work,sizeof(*v->work))||
    ((uintptr_t)v->work&7u)||!span(v->root,v->expanded_bytes)||!span(l,sizeof(*l))||((uintptr_t)l&3u)||
    !span(w,sizeof(*w))||((uintptr_t)w&7u))return false;
 const void *inputs[]={v,v->work,v->root,l};
 const unsigned sizes[]={sizeof(*v),sizeof(*v->work),v->expanded_bytes,sizeof(*l)};
 for(unsigned n=0;n<4;n++)if(!separate(w,sizeof(*w),inputs[n],sizes[n])||!separate(t,512,inputs[n],sizes[n])||
    !separate(records,LN_N58_DRAIN_LEGACY_BYTES,inputs[n],sizes[n]))return false;
 if(!separate(t,512,w,sizeof(*w))||!separate(records,LN_N58_DRAIN_LEGACY_BYTES,w,sizeof(*w))||
    !separate(t,512,records,LN_N58_DRAIN_LEGACY_BYTES))return false;
 w->error=0;w->layout=*l;return make(v,w,records,t);
}
bool ln_n58_drain_terminal2_decode(const struct ln_n58_drain_reference *r,
 const uint8_t *wire,uint8_t *expanded,unsigned capacity,
 struct ln_n58_drain_terminal2_work *w,struct ln_n58_drain_plan_view *v,uint8_t *records){
 if(!ln_n58_drain_reference_valid(r)||r->bytes<1544u||r->bytes>LN_N58_PLAN_STORED_MAX||
    !capacity||capacity>LN_N58_PLAN_EXPANDED_MAX||((uintptr_t)w&7u)||((uintptr_t)v&3u))return false;
 const void *p[]={r,wire,expanded,w,v,records};
 const unsigned size[]={sizeof(*r),r->bytes,capacity,sizeof(*w),sizeof(*v),LN_N58_DRAIN_LEGACY_BYTES};
 for(unsigned i=0;i<6;i++){
  if(!span(p[i],size[i]))return false;
  for(unsigned j=0;j<i;j++)if(!separate(p[i],size[i],p[j],size[j]))return false;
 }
 w->error=0;
 unsigned inner=ln_read_le32(wire+20);
 static const uint8_t magic[8]={'L','N','N','4','D','T','P','2'};
 if(!eq(wire,magic,8)||ln_read_le32(wire+8)!=2u||ln_read_le32(wire+12)!=512u||
    ln_read_le32(wire+16)!=r->bytes||inner<516u||inner>r->bytes-1028u||inner+1028u!=r->bytes||
    ln_read_le32(wire+24)!=512u||ln_read_le32(wire+28)!=1u||
    !eq(wire+96,r->installation_id,32)||!eq(wire+128,r->mount_nonce,32)||
    !ff(wire+224,284)||ln_read_le32(wire+508)!=ln_crc32(wire,508)||
    ln_read_le32(wire+r->bytes-4u)!=ln_crc32(wire,r->bytes-4u))return fail(w,1);
 const uint8_t *source=wire+512,*terminal=source+inner;
 if(!matches(wire,r->bytes,r->sha256)||!matches(source,inner,wire+32)||
    !matches(terminal,512,wire+64))return fail(w,2);
 w->source_reference=*r;w->source_reference.bytes=inner;w->source_reference.fragments=(inner+1403u)/1404u;
 for(unsigned n=0;n<32;n++)w->source_reference.sha256[n]=wire[32+n];
 if(!ln_n58_drain_plan_decode(&w->source_reference,source,expanded,capacity,&w->source,v))return fail(w,3);
 if(!matches(v->root,4096,wire+160)||!eq(wire+192,w->source.root.recovery_sha256,32))return fail(w,4);

 static const uint8_t tm[8]={'L','N','N','4','D','T','R','2'};
 if(!eq(terminal,tm,8)||ln_read_le32(terminal+8)!=2u||ln_read_le32(terminal+12)!=512u||
    !eq(terminal+244,w->source.root.recovery_sha256,32)||!eq(terminal+276,w->source.lease.retired,10)||
    !ff(terminal+286,222)||ln_read_le32(terminal+508)!=ln_crc32(terminal,508))return fail(w,5);
 struct ln_n58_drain_legacy_layout *l=&w->layout;
 uint32_t *fields[]={&l->control_block,&l->control_usn,&l->r_logical,&l->old_block,&l->old_sequence,&l->current_block,&l->log_block,&l->log_sequence};
 for(unsigned n=0;n<8;n++)*fields[n]=ln_read_le32(terminal+144+4*n);
 for(unsigned n=0;n<32;n++){l->old_sha256[n]=terminal[16+n];l->current_sha256[n]=terminal[48+n];}
 for(unsigned n=0;n<64;n++)l->difference[n]=terminal[80+n];
 if(!make(v,w,records,w->manifest)||!eq(terminal,w->manifest,512))return fail(w,10);
 /* The source bytes stay unchanged; future D0 binds the complete OUTER plan. */
 w->source.reference=*r;
 w->source.seal=ln_crc32((const uint8_t *)&w->source,offsetof(struct ln_n58_drain_plan_work,seal));
 return true;
}

bool ln_n58_drain_terminal2_context(const struct ln_n58_drain_reference *r,
 const uint8_t *wire,uint8_t *expanded,unsigned capacity,
 struct ln_n58_drain_terminal2_work *w,struct ln_n58_drain_plan_view *v,
 uint8_t *records,uint8_t *context){
 if(!ln_n58_drain_reference_valid(r)||
    !separate(context,4096,r,sizeof(*r))||!separate(context,4096,wire,r->bytes)||
    !separate(context,4096,expanded,capacity)||!separate(context,4096,w,sizeof(*w))||
    !separate(context,4096,v,sizeof(*v))||!separate(context,4096,records,LN_N58_DRAIN_LEGACY_BYTES)||
    !ln_n58_drain_terminal2_decode(r,wire,expanded,capacity,w,v,records))return false;
 const struct ln_n58_wal_baseline *b=&w->source.baseline;
 const uint8_t *commit=records+12u*4112u;unsigned free_count=ln_read_le16(commit+8),used=0;
 if(free_count!=19u&&free_count!=20u)return fail(w,11);
 for(unsigned ce=0;ce<4;ce++)for(unsigned n=0;n<free_count;n++){
  unsigned vb=ln_read_le16(commit+14+n*2);uint16_t physical;
  if(!ln_n58_wal_baseline_physical(b,ce,vb,&physical))return fail(w,11);

  for(unsigned j=0;j<w->sequence.count;j++){
   const struct ln_n58_vfl_retirement_step *s=w->sequence.step+j;
   if(ce==s->ce&&vb==s->change.virtual_block)physical=(uint16_t)s->prepared.replacement_physical;
  }
  for(unsigned j=0;j<w->sequence.count;j++)if(ce==w->target[j].ce&&physical==w->target[j].failed_physical)return fail(w,11);
  if(ln_n58_recovery_pins_protected(&w->source.pins,ce,(uint32_t)physical*128u))return fail(w,11);
  w->terminal_units[used++]=(struct ln_n58_context_unit){.block=physical,.virtual_block=(uint16_t)vb,.ce=(uint8_t)ce,.role=LN_N58_CONTEXT_DATA};
 }
 for(unsigned j=0;j<w->sequence.count;j++)w->terminal_units[used++]=(struct ln_n58_context_unit){
  .block=(uint16_t)w->target[j].failed_physical,.virtual_block=UINT16_MAX,.ce=(uint8_t)w->target[j].ce,.role=LN_N58_CONTEXT_RETIRED};
 for(unsigned n=0;n<used;n++)for(unsigned j=0;j<n;j++){
  struct ln_n58_context_unit *a=w->terminal_units+n,*bunit=w->terminal_units+j;
  if(a->ce<bunit->ce||(a->ce==bunit->ce&&a->block<bunit->block)){
    struct ln_n58_context_unit temporary=*a;*a=*bunit;*bunit=temporary;
  }
 }
 struct ln_n58_context_plan plan={.kind=LN_N58_CONTEXT_DRAIN,.control_usn=w->layout.control_usn,
    .data_sequence=ln_read_le32(commit+4),.units=used,.unit=w->terminal_units};
 for(unsigned n=0;n<3;n++)plan.controls[n]=ln_read_le16(b->wire+72+2*n);
 for(unsigned n=0;n<32;n++){plan.legacy_sha256[n]=w->context_sha256[n];plan.admission_sha256[n]=r->sha256[n];}
 for(unsigned ce=0;ce<4;ce++)for(unsigned n=0;n<32;n++){
  plan.vfl_sha256[ce][n]=w->vfl_sha256[ce][n];
  plan.factory_sha256[ce][n]=v->init[336+32*ce+n];
 }
 if(!ln_n58_context_encode(&w->source.context,&plan,context))return fail(w,12);
 return true;
}


static void copy(uint8_t *destination,const void *source,unsigned bytes){
 const uint8_t *data=source;
 for(unsigned n=0;n<bytes;n++)destination[n]=data[n];
}
static void header(uint8_t *wire,const char magic[8],unsigned version,unsigned bytes){
 for(unsigned n=0;n<512u;n++)wire[n]=255;
 copy(wire,magic,8);
 ln_write_le32(wire+8,version);ln_write_le32(wire+12,512u);ln_write_le32(wire+16,bytes);
}
static void pack_source(uint8_t *wire,const uint8_t *bundle,unsigned base_bytes,unsigned map_bytes,
 unsigned stored,struct ln_n58_drain_reference *source){
 const uint8_t *init=bundle+4096,*map=init+4096,*lease=map+map_bytes,*base=lease+4096;
 unsigned bytes=516u+stored;
 header(wire,"LNN4DRP1",1,bytes);
 ln_write_le32(wire+20,12288u+map_bytes+base_bytes);ln_write_le32(wire+24,stored);
 ln_write_le32(wire+28,base_bytes);ln_write_le32(wire+32,map_bytes);
 ln_write_le32(wire+36,1u);ln_write_le32(wire+40,0u);
 ln_write_le32(wire+44,ln_read_le32(bundle+16));ln_write_le32(wire+48,ln_read_le32(bundle+720));
 copy(wire+52,bundle+144,4);copy(wire+56,bundle+32,8);
 copy(wire+64,bundle+788,32);copy(wire+96,bundle+400,32);
 hash(bundle,4096,wire+128);hash(init,4096,wire+160);hash(base,base_bytes,wire+192);
 hash(map,map_bytes,wire+224);hash(lease,4096,wire+256);
 copy(wire+288,bundle+972,32);hash(wire+512,stored,wire+320);
 copy(wire+352,lease+16,8);copy(wire+360,bundle+40,12);copy(wire+372,base+60,4);
 ln_write_le32(wire+508,ln_crc32(wire,508));
 ln_write_le32(wire+bytes-4,ln_crc32(wire,bytes-4));
 source->bytes=bytes;source->fragments=(bytes+1403u)/1404u;
 hash(wire,bytes,source->sha256);
 copy(source->installation_id,wire+64,32);copy(source->mount_nonce,wire+96,32);
}

bool ln_n58_drain_terminal2_pack(const uint8_t *bundle,unsigned base_bytes,unsigned map_bytes,
 const struct ln_n58_drain_legacy_layout *layout,uint8_t *wire,struct ln_n58_drain_reference *reference,
 uint32_t *table,uint8_t *expanded,struct ln_n58_drain_terminal2_work *w,
 struct ln_n58_drain_plan_view *v,uint8_t *records,uint8_t *context){
 if(base_bytes<516u||base_bytes>LN_N58_WAL_SNAPSHOT_MAX||map_bytes<144u||map_bytes>LN_N58_RECOVERY_MAP_MAX||
    ((uintptr_t)w&7u)||((uintptr_t)v&3u)||((uintptr_t)reference&3u)||((uintptr_t)layout&3u))return false;
 unsigned expanded_bytes=12288u+map_bytes+base_bytes;
 if(expanded_bytes>LN_N58_PLAN_EXPANDED_MAX)return false;
 const void *p[]={bundle,layout,wire,reference,table,expanded,w,v,records,context};
 const unsigned sizes[]={expanded_bytes,sizeof(*layout),LN_N58_PLAN_STORED_MAX,sizeof(*reference),
    LN_N58_PLAN_PACK_SLOTS*sizeof(*table),expanded_bytes,sizeof(*w),sizeof(*v),LN_N58_DRAIN_LEGACY_BYTES,4096u};
 for(unsigned n=0;n<10u;n++){
    if(!span(p[n],sizes[n]))return false;
    for(unsigned j=0;j<n;j++)if(!separate(p[n],sizes[n],p[j],sizes[j]))return false;
 }
 uint8_t *source=wire+512;
 unsigned stored=ln_n58_recovery_plan_pack(bundle,expanded_bytes,source+512,
    LN_N58_PLAN_STORED_MAX-1544u,table);
 if(!stored)return false;
 struct ln_n58_drain_reference source_ref;
 pack_source(source,bundle,base_bytes,map_bytes,stored,&source_ref);
 if(!ln_n58_drain_plan_decode(&source_ref,source,expanded,expanded_bytes,&w->source,v))return false;
 w->layout=*layout;w->error=0;
 uint8_t *manifest=source+source_ref.bytes;
 if(!make(v,w,records,manifest))return false;
 unsigned bytes=source_ref.bytes+1028u;
 header(wire,"LNN4DTP2",2,bytes);
 ln_write_le32(wire+20,source_ref.bytes);ln_write_le32(wire+24,512u);ln_write_le32(wire+28,1u);
 copy(wire+32,source_ref.sha256,32);hash(manifest,512,wire+64);
 copy(wire+96,source_ref.installation_id,32);copy(wire+128,source_ref.mount_nonce,32);
 hash(bundle,4096,wire+160);copy(wire+192,w->source.root.recovery_sha256,32);
 ln_write_le32(wire+508,ln_crc32(wire,508));ln_write_le32(wire+bytes-4,ln_crc32(wire,bytes-4));
 *reference=source_ref;reference->bytes=bytes;reference->fragments=(bytes+1403u)/1404u;
 hash(wire,bytes,reference->sha256);
 return ln_n58_drain_terminal2_context(reference,wire,expanded,expanded_bytes,w,v,records,context);
}
