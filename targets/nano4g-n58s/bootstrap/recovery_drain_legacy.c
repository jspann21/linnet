#include "recovery_drain_legacy.h"
#include "ftl_control.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
 uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool matches(const uint8_t *p,unsigned n,const uint8_t *expected){
 struct ln_sha256 h;uint8_t d[32];ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,d);return equal(d,expected,32);
}
static bool identity(const uint8_t *p){unsigned z=0,f=0;for(unsigned n=0;n<32;n++){z+=p[n]==0;f+=p[n]==255;}return z!=32&&f!=32;}
static bool fail(struct ln_n58_drain_legacy_work *w,unsigned e){w->error=e;return false;}
bool ln_n58_drain_legacy_build(const struct ln_n58_drain_plan_view *v,
 const struct ln_n58_drain_legacy_layout *l,struct ln_n58_drain_legacy_work *w,uint8_t *out){
 if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->work,sizeof(*v->work))||
    ((uintptr_t)v->work&7u)||!span(l,sizeof(*l))||((uintptr_t)l&3u)||
    !span(w,sizeof(*w))||((uintptr_t)w&7u)||!span(out,LN_N58_DRAIN_LEGACY_BYTES)||
    !span(v->root,v->expanded_bytes))return false;
 const void *inputs[]={v,v->work,v->root,l};
 const unsigned sizes[]={sizeof(*v),sizeof(*v->work),v->expanded_bytes,sizeof(*l)};
 for(unsigned n=0;n<4;n++)if(!separate(w,sizeof(*w),inputs[n],sizes[n])||
    !separate(out,LN_N58_DRAIN_LEGACY_BYTES,inputs[n],sizes[n]))return false;
 if(!separate(w,sizeof(*w),out,LN_N58_DRAIN_LEGACY_BYTES))return false;
 w->error=0;
 const struct ln_n58_drain_plan_work *p=v->work;const struct ln_n58_wal_baseline *b=&p->baseline;
 if(p->error||p->seal!=ln_crc32((const uint8_t *)p,offsetof(struct ln_n58_drain_plan_work,seal))||
    v->expanded_bytes!=12288u+v->map_bytes+v->base_bytes||v->map_bytes<144u||
    v->map_bytes>LN_N58_RECOVERY_MAP_MAX||v->base_bytes<516u||v->base_bytes>LN_N58_WAL_SNAPSHOT_MAX||
    v->init!=v->root+4096u||v->map!=v->root+8192u||v->lease!=v->map+v->map_bytes||
    v->base!=v->lease+4096u||b->wire!=v->base||b->bytes!=v->base_bytes||b->logs||b->free_count!=20||
    b->usable>4096u||b->logical!=b->usable-23u||b->entries[9]!=12u||b->size[9]!=12u*4112u||
    !(b->flags&LN_N58_WAL_BASELINE_REFERENCES))return fail(w,1);
 if(!ln_n58_recovery_root_encode(&p->root,w->canonical,w->projection)||!equal(w->canonical,v->root,4096)||
    !matches(v->init,4096,p->root.state.context_sha256)||!matches(v->map,v->map_bytes,p->root.map.sha256)||
    !matches(v->base,v->base_bytes,p->lease.snapshot_sha256)||
    !ln_n58_wal_lease_encode(&p->policy,&p->lease,w->canonical)||!equal(w->canonical,v->lease,4096))return fail(w,2);
 unsigned source_usn=ln_read_le32(b->wire+52),target=l->control_block;bool member=false;
 for(unsigned n=0;n<3;n++)if(target==ln_read_le16(b->wire+72+2*n))member=true;
 if(!member||target==ln_read_le32(b->wire+56)/512u||!l->control_usn||l->control_usn>=source_usn||
    source_usn-l->control_usn>=0x80000000u||l->r_logical>=b->logical||
    l->old_block>=b->usable||!l->old_block||l->current_block>=b->usable||
    !l->old_sequence||l->old_sequence>b->sequence||
    l->current_block!=ln_read_le16(b->section[3]+6*l->r_logical)||
    l->current_block!=ln_read_le16(b->section[5]+2*l->r_logical)||
    !identity(l->old_sha256)||!identity(l->current_sha256))return fail(w,3);
 unsigned changed=0;for(unsigned n=0;n<64;n++)for(unsigned bit=0;bit<8;bit++)changed+=(l->difference[n]>>bit)&1u;
 if(changed>=512u||(!changed&&!equal(l->old_sha256,l->current_sha256,32))||
    (changed&&equal(l->old_sha256,l->current_sha256,32))||
    (l->current_block==l->old_block&&(changed||l->old_sequence!=ln_read_le32(b->section[3]+6*l->r_logical+2)))||
    (changed&&(!l->log_block||l->log_block==l->old_block||l->log_sequence!=b->sequence+1u||
       l->log_sequence==UINT32_MAX||l->log_sequence<=l->old_sequence))||
    (!changed&&(l->log_block!=UINT32_MAX||l->log_sequence)))return fail(w,4);
 /* Every mapped R slice must lie in the exact original reservation. */
 const uint8_t *m=v->map;unsigned count=ln_read_le32(m+24);
 if(count<1u||count>1024u||v->map_bytes!=132u+count*12u)return fail(w,5);
 for(unsigned n=0;n<count;n++){
    const uint8_t *entry=m+128u+12u*n;unsigned ce=entry[8];
    uint16_t physical;
    if(ce>=4u||!ln_n58_wal_baseline_physical(b,ce,l->old_block,&physical)||
       ln_read_le32(entry)/128u!=physical)return fail(w,5);
 }
 uint16_t free[20];unsigned free_count=0;bool found_old=l->old_block==l->current_block,found_log=!changed;
 for(unsigned n=0;n<20;n++){
    unsigned block=ln_read_le16(b->section[7]+2*n);
    if(block==l->old_block&&l->old_block!=l->current_block){found_old=true;block=l->current_block;}
    if(changed&&block==l->log_block){found_log=true;continue;}
    free[free_count++]=(uint16_t)block;
 }
 if(!found_old||!found_log||free_count!=(changed?19u:20u))return fail(w,6);
 for(unsigned n=0;n<free_count;n++)for(unsigned j=0;j<n;j++)if(free[n]<free[j]){uint16_t x=free[n];free[n]=free[j];free[j]=x;}
 for(unsigned n=0;n<free_count;n++)if(free[n]==l->old_block||(changed&&free[n]==l->log_block)||
    (n&&free[n]<=free[n-1]))return fail(w,6);
 for(unsigned n=0;n<12u*4112u;n++)out[n]=b->section[9][n];
 uint8_t *context=out+12u*4112u;for(unsigned n=0;n<4096;n++)context[n]=b->section[0][n];
 ln_write_le32(context,l->control_usn);ln_write_le32(context+4,changed?l->log_sequence:b->sequence);
 context[8]=(uint8_t)free_count;context[9]=0;context[10]=context[11]=0;
 for(unsigned n=0;n<20;n++){unsigned block=n<free_count?free[n]:0xffffu;context[14+2*n]=(uint8_t)block;context[15+2*n]=(uint8_t)(block>>8);}
 /* Only the block sentinel decides whether an ordinary/scratch slot is live.
  * Retain all stale sequence/logical/pointer/counter fields in unused slots. */
 for(unsigned n=0;n<18;n++)context[0x1a8u+20*n]=context[0x1a9u+20*n]=255;
 if(changed){
    uint8_t *r=context+0x1a4;ln_write_le32(r,l->log_sequence);
    r[4]=(uint8_t)l->log_block;r[5]=(uint8_t)(l->log_block>>8);
    r[6]=(uint8_t)l->r_logical;r[7]=(uint8_t)(l->r_logical>>8);
    r[12]=r[14]=(uint8_t)changed;r[13]=r[15]=(uint8_t)(changed>>8);ln_write_le32(r+16,0);
 }
 const unsigned offsets[]={0x38,0x80,0x110,0x320,0x3d0},counts[]={2,2,5,2,1},types[]={0x44,0x46,0x45,0x49,0x47};
 unsigned index=0;
 for(unsigned group=0;group<5;group++)for(unsigned part=0;part<counts[group];part++,index++){
    uint8_t *record=out+index*4112u,*meta=record+4096;
    if(meta[9]!=types[group]||meta[8]!=255u||ln_read_le32(meta+4)!=(0xffff0000u|part))return fail(w,7);
    if(group==0){
       for(unsigned n=0;n<2048u&&part*2048u+n<b->logical;n++){
          unsigned logical=part*2048u+n,block=logical==l->r_logical?l->old_block:ln_read_le16(b->section[5]+logical*2u);
          record[2*n]=(uint8_t)block;record[2*n+1]=(uint8_t)(block>>8);
       }
    }else if(group==2){
       unsigned rank=0;
       for(unsigned n=0;n<2048u&&part*2048u+n<17u*512u;n++){
          unsigned logical=part*2048u+n,value=0xffffu;
          if(logical<512u&&((l->difference[logical>>3]>>(logical&7u))&1u))value=rank++;
          record[2*n]=(uint8_t)value;record[2*n+1]=(uint8_t)(value>>8);
       }
    }
    uint32_t page=target*512u+index;ln_write_le32(meta,l->control_usn);ln_write_le32(meta+4,0xffff0000u|part);
    ln_write_le32(record+4106,page);record[4110]=record[4111]=255;
    ln_write_le32(context+offsets[group]+4u*part,page);
 }
 ln_write_le32(context+0x318,target*512u+12u);ln_write_le32(context+0x31c,1u);
 uint8_t *meta=context+4096;ln_write_le32(meta,l->control_usn);ln_write_le32(meta+4,UINT32_MAX);meta[8]=255;meta[9]=0x43;
 ln_write_le32(context+4106,target*512u+12u);context[4110]=context[4111]=255;
 return true;
}
