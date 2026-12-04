/* Included only by the read-only native preparation mapper. The collector
 * borrows the mapper's DMA window for one command at a time; all retained
 * buffers are ordinary CPU memory. There are no erase/program callbacks. */
#include "volume_initial_relocation.h"
#include "linnet_build.h"
#include "boot/include/linnet_bytes.h"
bool ln_n58_volume_relocation_return_ready(void){
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
    if(!ln_n58_volume_initial_commission_return_ready())return false;
#endif
    return !relocation_reader&&ln_n58_nand_dma_idle();
}

static void relocation_hash(const void *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static void relocation_words(struct ln_sha256 *h,const uint32_t *words,unsigned count){
    for(unsigned i=0;i<count;i++){uint8_t v[4];put32(v,words[i]);ln_sha256_update(h,v,4);}
}
static void relocation_domain(struct ln_sha256 *h,const char *domain){
    ln_sha256_init(h);ln_sha256_update(h,(const uint8_t *)domain,8);
}
static bool relocation_fail(struct ln_n58_relocation_work *w,unsigned why){
    if(!w->error)w->error=why;
    w->unsafe_latched|=!ln_n58_nand_dma_idle();w->phase=LN_N58_RELOCATION_FAILED;
    if(!w->unsafe_latched&&relocation_reader==w)relocation_reader=0;
    return false;
}
static bool relocation_live(uint32_t epoch){
    if(!epoch||epoch==UINT32_MAX||phase!=READY||error||provenance_epoch!=epoch||!ln_n58_nand_dma_idle())return false;
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(raw_source_owner||raw_source_unsafe)return false;
#endif
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_failed||boot_program_unsafe)return false;
#endif
    return true;
}
static bool relocation_layout(const struct ln_n58_relocation_work *w,const struct ln_n58_relocation_inputs *in){
    if(!w||!in||((uintptr_t)w&7u)||((uintptr_t)in&3u)||!source_destination(w,sizeof(*w))||
       !source_destination(in,sizeof(*in))||!source_separate(w,sizeof(*w),&relocation_reader,sizeof(relocation_reader))||
       !source_separate(w,sizeof(*w),in,sizeof(*in))||!in->reference||!in->capture||
       (((uintptr_t)in->reference|(uintptr_t)in->capture|(uintptr_t)in->installation|(uintptr_t)in->pins)&3u)||
       !source_destination(in->capture,sizeof(*in->capture))||!source_destination(in->reference,sizeof(*in->reference))||
       ((uintptr_t)in->root&7u)||!in->capture->count||!in->capture->capacity||
       in->capture->count>in->capture->capacity||in->capture->capacity>1024u||
       ((uintptr_t)in->capture->slices&3u)||in->reference->bytes!=ln_n58_recovery_map_bytes(in->capture->count))return false;
    const void *p[]={in->root,in->installation,in->capture,in->reference,in->pins,in->map,in->placement,
        in->admission,in->parameters,in->initializer_build_id,in->boot_sha256,in->capture->slices,in->chip_ids};
    const unsigned size[]={sizeof(*in->root),sizeof(*in->installation),sizeof(*in->capture),sizeof(*in->reference),
        sizeof(*in->pins),in->reference->bytes,352,1024,512,32,128,in->capture->capacity*sizeof(*in->capture->slices),64};
    for(unsigned i=0;i<13;i++){
        if(!source_destination(p[i],size[i])||!source_separate(p[i],size[i],&relocation_reader,sizeof(relocation_reader)))return false;
        if(!source_separate(w,sizeof(*w),p[i],size[i])||!source_separate(in,sizeof(*in),p[i],size[i]))return false;
        for(unsigned j=0;j<i;j++)if(!source_separate(p[i],size[i],p[j],size[j]))return false;
    }
    return true;
}
/* Reconstruct the canonical observation proof from the actual frozen native
 * capture, rather than granting authority to its state flags or report CRC. */
static bool relocation_bind(struct ln_n58_relocation_work *w,uint8_t binding[32]){
    const struct ln_n58_relocation_inputs *in=&w->in;
    const struct ln_n58_recovery_root *r=in->root;
    const struct ln_n58_recovery_capture *c=in->capture;
    const uint8_t *q=in->placement,*adm=in->admission;
    const struct ln_n58_recovery_reference *ref=in->reference;
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    uint8_t e[1024],descriptor[256],sha[32],proposal[32],nonce[32];
    struct ln_n58_initial_parameters p;struct ln_sha256 h;
    struct ln_n58_initial_quarantine_target target;
    if(!relocation_live(in->epoch)||!in->mount_epoch||in->mount_epoch==UINT32_MAX||
       !same(build,in->initializer_build_id,32)||banks!=4u||sbpages!=512u||bankshift!=2u||sbshift!=9u||
       !ln_n58_volume_evidence(in->epoch,e)||!same(e,adm,1024)||
       !ln_n58_initial_parameters_decode(in->parameters,true,&p)||!p.initial_os||
       !ln_n58_recovery_installation_encode(in->installation,true,descriptor)||!same(descriptor,in->parameters+104,256)||
       !ln_n58_recovery_installation_matches(in->installation,r)||
       r->native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||r->state.generation!=1u||r->state.membership_generation!=1u||
       r->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||r->state.flags||r->map_schema||r->map.bytes||r->map.fragments||
       !ln_bytes_zero(r->map.sha256,32)||r->state.primary_bank||r->state.apple_bank!=1u||
       r->state.physical_blocks!=blocks||r->state.physical_bytes!=4096u+spare||r->state.usable!=usable||
       r->state.control_usn!=get32(e+48)||r->state.data_sequence!=get32(e+56)||
       !same(r->state.context_sha256,e+80,32)||!same(r->state.vfl_sha256[0],e+176,128)||
       !same(r->state.factory_sha256[0],e+304,128)||p.apple_bytes!=r->state.apple_bytes||
       p.current_bytes!=p.apple_bytes||!same(p.current_sha256,r->state.apple_sha256,32)||
       p.desired_bytes!=r->state.bootstrap_bytes||!same(p.desired_sha256,r->state.bootstrap_sha256,32)||
       p.os_bytes!=r->state.slot_bytes[0]||!same(p.os_sha256,r->state.slot_sha256[0],32)||
       !ln_n58_recovery_root_encode(r,w->raw,w->projection)||
       ln_n58_initial_quarantine_candidate(r,&target)!=LN_N58_INITIAL_QUARANTINE_CANDIDATE||
       target.ce!=3u||target.physical_block!=target.virtual_block||
       !c->complete||c->active||!c->provisional||c->error||c->epoch!=in->epoch||c->mapping_epoch!=in->epoch||
       c->media_first!=r->state.media_first_page||c->media_pages!=r->state.media_pages||c->copied!=r->recovery_bytes||
       c->policy.banks!=4u||c->policy.blocks!=blocks||c->policy.image_bytes!=r->recovery_bytes||
       c->policy.wal_abi!=r->wal_abi||!same(c->policy.installation_id,r->state.installation_id,32)||
       !same(c->policy.image_sha256,r->recovery_sha256,32)||!same(in->boot_sha256[1],in->boot_sha256[2],32)||
       !same(in->boot_sha256[2],in->boot_sha256[3],32))return false;
    relocation_hash(w->raw,4096,proposal);
    /* The active preparation owns the twice-acquired boot-admission IDs.
     * Reuse that exact retained result without restarting READID traffic. */
    for(unsigned ce=0;ce<4;ce++)if(get32(in->chip_ids+16u*ce)||!same(in->chip_ids+16u*ce+4,r->state.chip_id[ce],12)||
            r->state.parity[ce]!=parity[ce]||parity[ce]!=e[72+ce])return false;
    for(unsigned n=0;n<3;n++)if(r->state.controls[n]!=get16(e+64+2u*n)||r->state.anchor_bank[n]!=n+1u)return false;
    relocation_domain(&h,"LNN4RPO1");ln_sha256_update(&h,proposal,32);ln_sha256_update(&h,adm,1024);
    ln_sha256_update(&h,in->boot_sha256[0],128);ln_sha256_finish(&h,nonce);
    if(!same(nonce,c->policy.mount_nonce,32)||!same(q,(const uint8_t *)"LNN4RPO1",8)||
       get32(q+8)!=1u||get32(q+12)!=352u||get32(q+16)!=c->epoch||get32(q+20)!=c->mapping_epoch||
       get32(q+24)!=ref->bytes||get32(q+28)!=c->count||get32(q+32)!=r->recovery_bytes||
       get32(q+36)!=in->pins->protected_blocks||get32(q+40)||get32(q+44)!=15u||get32(q+48)||
       get32(q+52)!=target.ce||get32(q+56)!=target.physical_block||get32(q+60)||
       !same(q+64,proposal,32)||!same(q+128,ref->sha256,32)||!same(q+160,r->recovery_sha256,32)||
       !same(q+192,nonce,32)||!same(q+256,in->installation->id,32)||!ln_bytes_zero(q+320,28)||
       get32(q+348)!=ln_crc32(q,348))return false;
    relocation_hash(adm,1024,sha);if(!same(sha,q+96,32))return false;
    relocation_hash(in->boot_sha256[0],128,sha);if(!same(sha,q+224,32))return false;
    w->rebuilt=(struct ln_n58_recovery_pins){0};
    if(!ln_n58_recovery_pins_build(&w->rebuilt,&c->policy,ref,in->map,ref->bytes)||
       !same((const uint8_t *)&w->rebuilt,(const uint8_t *)in->pins,
            __builtin_offsetof(struct ln_n58_recovery_pins,complete)+sizeof(bool))||
       ln_n58_recovery_pins_protected(&w->rebuilt,3,target.physical_block*128u))return false;
    relocation_hash(w->rebuilt.blocks[0],sizeof(w->rebuilt.blocks),sha);if(!same(sha,q+288,32))return false;
    for(unsigned n=0;n<c->count;n++){
        struct ln_n58_recovery_slice s;
        if(!ln_n58_recovery_map_slice(in->map,ref->bytes,n,&s)||
           !same((const uint8_t *)&s,(const uint8_t *)(c->slices+n),sizeof(s)))return false;
    }
    relocation_domain(&h,"LNN4RIN1");ln_sha256_update(&h,q,352);ln_sha256_update(&h,in->parameters,512);
    ln_sha256_update(&h,build,32);ln_sha256_update(&h,in->chip_ids,64);
    relocation_words(&h,&in->mount_epoch,1);ln_sha256_finish(&h,binding);
    return relocation_live(in->epoch);
}
static bool relocation_pair(struct ln_n58_relocation_work *w,unsigned ce,unsigned row){
    if(!relocation_live(w->epoch)||ce>=4u||row<128u||row>=blocks*128u)return relocation_fail(w,2);
    cache_valid=false;
    for(unsigned i=0;i<2;i++){
        w->last_status=ln_n58_nand_raw_window(ce,row,volume.raw);last_hardware=w->last_status;w->reads++;
        if(w->last_status!=1u||!relocation_live(w->epoch)){
            w->unsafe_latched|=w->last_status!=1u;
            return relocation_fail(w,3);
        }
        if(!i)copy(w->raw,volume.raw,4096u+spare);
        else if(!same(w->raw,volume.raw,4096u+spare))return relocation_fail(w,4);
    }
    return true;
}
static bool relocation_page(unsigned ce){
    unsigned used=10u+8u*(512u+parity[ce]);
    return used<=4096u+spare&&erased(volume.raw+used,4096u+spare-used)&&decode(parity[ce],false);
}
/* Stock discovery tries both BCH geometries, including their correcting
 * decoder. An exact page in our selected geometry must have no competing
 * valid context interpretation. All decoding operates on the retained pair. */
static bool relocation_context(struct ln_n58_relocation_work *w,unsigned ce,unsigned row){
    unsigned alternative=parity[ce]==26u?13u:26u;
    if(10u+8u*(512u+alternative)<=4096u+spare&&context_possible(alternative)){
        bool competing=decode(alternative,true)&&context_sane(row);
        copy(volume.raw,w->raw,4096u+spare);
        if(competing)return false;
    }
    return relocation_page(ce)&&context_sane(row);
}
bool ln_n58_volume_relocation_begin(struct ln_n58_relocation_work *w,const struct ln_n58_relocation_inputs *in){
    if(relocation_reader||!relocation_layout(w,in)||w->phase!=LN_N58_RELOCATION_OFF)return false;
    /* Clear the retained DRAM allocation in place. Aggregate initialization
     * of this workspace can materialize a second copy on the native stack. */
    __builtin_memset(w,0,sizeof(*w));
    w->in=*in;w->epoch=in->epoch;
    relocation_reader=w;
    if(!relocation_bind(w,w->initial_input_sha256))return relocation_fail(w,1);
    struct ln_n58_initial_quarantine_target t;uint32_t owner[4];unsigned pb;
    if(ln_n58_initial_quarantine_candidate(in->root,&t)!=LN_N58_INITIAL_QUARANTINE_CANDIDATE||
       !quarantine_owner(t.virtual_block,owner)||owner[0]!=2u||owner[1]>=usable-23u||
       volume.base[owner[1]]!=t.virtual_block||!resolve(t.ce,t.virtual_block,&pb)||pb!=t.physical_block||
       ln_n58_factory_bbt_excluded(factory+t.ce,pb)||!volume.sequence[owner[1]]||
       volume.sequence[owner[1]]>recovery.maximum||recovery.maximum==UINT32_MAX||
       recovery.maximum-volume.sequence[owner[1]]>=0x80000000u)return relocation_fail(w,5);
    w->closing_usn=volume.sequence[owner[1]];w->maximum=recovery.maximum;
    struct ln_n58_initial_witness *d=&w->draft;
    d->mode=LN_N58_INITIAL_WITNESS_RECLAIM;d->blocks=blocks;d->physical_bytes=4096u+spare;
    d->pages_per_block=128;d->parity_bytes=parity[t.ce];d->ce=t.ce;d->virtual_block=t.virtual_block;
    d->old_physical=pb;d->logical_block=owner[1];d->closing_sequence=w->closing_usn;
    d->apple_prefix_rows=(in->root->state.apple_bytes+1535u)/1536u;
    relocation_hash(ln_n58_initial_quarantine_policy,512,d->binding[LN_N58_WITNESS_POLICY]);
    relocation_hash(in->parameters+104,256,d->binding[LN_N58_WITNESS_INSTALLATION]);
    copy(d->binding[LN_N58_WITNESS_PROPOSAL],in->placement+64,32);
    copy(d->binding[LN_N58_WITNESS_ADMISSION],in->placement+96,32);
    struct ln_sha256 h;relocation_domain(&h,"LNN4RPL1");ln_sha256_update(&h,in->placement,352);
    relocation_words(&h,&in->reference->bytes,1);ln_sha256_update(&h,in->map,in->reference->bytes);
    ln_sha256_finish(&h,d->binding[LN_N58_WITNESS_RECOVERY_PLACEMENT]);
    relocation_domain(&h,"LNN4BOT1");const uint32_t bw[]={d->physical_bytes,128,4,0};relocation_words(&h,bw,4);
    ln_sha256_update(&h,in->boot_sha256[0],128);ln_sha256_finish(&h,d->binding[LN_N58_WITNESS_BOOT_PREIMAGE]);
    ln_sha256_init(&w->recovery);w->phase=LN_N58_RELOCATION_RECOVERY;return true;
}
static bool relocation_recovery(struct ln_n58_relocation_work *w){
    const struct ln_n58_relocation_inputs *in=&w->in;struct ln_n58_recovery_slice s;
    if(w->index>=in->capture->count||!ln_n58_recovery_map_slice(in->map,in->reference->bytes,w->index,&s)||
       !same((const uint8_t *)&s,(const uint8_t *)(in->capture->slices+w->index),sizeof(s))||
       !ln_n58_recovery_pins_protected(&w->rebuilt,s.ce,s.row)||!relocation_pair(w,s.ce,s.row)||
       !relocation_page(s.ce))return relocation_fail(w,6);
    ln_sha256_update(&w->recovery,volume.data+s.offset,s.bytes);
    if(++w->index==in->capture->count){
        uint8_t hash[32];ln_sha256_finish(&w->recovery,hash);
        if(!same(hash,in->installation->recovery_sha256,32))return relocation_fail(w,6);
        w->index=0;w->phase=LN_N58_RELOCATION_SELECTED;
    }
    return true;
}
static bool relocation_selected(struct ln_n58_relocation_work *w){
    if(w->index>=32u)return relocation_fail(w,7);
    unsigned ce=w->index/8u,page=w->index%8u;
    const struct ln_n58_vfl_snapshot *v=vfl_selected+ce;struct ln_n58_vfl_sequence_source *s=w->selected+ce;
    if(!page){
        if(!ln_n58_vfl_snapshot_valid(v)||v->valid_mask!=255u||v->failed_mask||v->conflict||
           !same(v->data,volume.contexts[ce],2048))return relocation_fail(w,7);
        copy(s->data,v->data,4096);copy(s->metadata,v->metadata,10);s->row=v->first_row;
    }
    if(!relocation_pair(w,ce,s->row+page)||!relocation_context(w,ce,s->row+page)||
       !same(volume.data,s->data,4096)||!same(volume.raw,s->metadata,10))return relocation_fail(w,7);
    if(++w->index!=32u)return true;
    uint32_t minimum=UINT32_MAX,maximum=0;
    for(unsigned bank_index=0;bank_index<4;bank_index++){
        uint32_t counter=get32(w->selected[bank_index].data);
        if(counter<minimum)minimum=counter;
        if(counter>maximum)maximum=counter;
    }
    if(maximum-minimum>=0x80000000u)return relocation_fail(w,7);
    for(unsigned bank_index=0;bank_index<4;bank_index++)if(get32(w->selected[bank_index].data)==maximum){
        for(unsigned i=0;i<3;i++)if(get16(w->selected[bank_index].data+0x69au+2u*i)!=control.controls[i])
            return relocation_fail(w,7);
    }
    struct ln_n58_initial_witness *d=&w->draft;
    struct ln_n58_vfl_retirement_target target={d->ce,d->virtual_block,d->old_physical};
    if(!ln_n58_vfl_retirement_sequence_prepare(w->selected,factory,control.controls,&target,1,&w->sequence)||
       w->sequence.count!=1u)return relocation_fail(w,8);
    const struct ln_n58_vfl_retirement_step *step=w->sequence.step;
    const struct ln_n58_vfl_prepared *next=&step->prepared;
    struct ln_n58_initial_quarantine_target policy_target;
    if(ln_n58_initial_quarantine_candidate(w->in.root,&policy_target)!=LN_N58_INITIAL_QUARANTINE_CANDIDATE||
       !ln_n58_vfl_prepared_valid(next)||!next->erase_required||next->destination_row%128u||
       get32(next->data)==UINT32_MAX||
       ln_n58_initial_quarantine_replacement(&policy_target,next->data,factory+d->ce,usable)!=next->replacement_physical||
       next->source_row!=w->selected[d->ce].row||next->failed_physical!=d->old_physical||
       ln_n58_recovery_pins_protected(&w->rebuilt,d->ce,next->destination_row)||
       ln_n58_recovery_pins_protected(&w->rebuilt,d->ce,next->replacement_physical*128u))return relocation_fail(w,8);
    d->old_context_row=next->source_row;d->next_context_row=next->destination_row;
    d->spare_physical=next->replacement_physical;d->spare_slot=step->change.spare_slot;
    copy(d->binding[LN_N58_WITNESS_OLD_VFL],w->in.admission+176+32u*d->ce,32);
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,next->data,4096);
    ln_sha256_update(&h,next->metadata,10);relocation_words(&h,&d->next_context_row,1);
    ln_sha256_finish(&h,d->binding[LN_N58_WITNESS_NEXT_VFL]);
    relocation_domain(&w->census,"LNN4RNG1");const uint32_t words[]={d->ce,blocks,4096u+spare,128};
    relocation_words(&w->census,words,4);w->index=0;w->phase=LN_N58_RELOCATION_RINGS;return true;
}
/* Each viable historical group can be selected by a cold reader. Require
 * the same one-way pool and raw ring membership, a never-allocated candidate
 * spare, no virtual preimage of the target raw ring, and an unchanged direct
 * source. This strict subset refuses ambiguous earlier allocation histories. */
static bool relocation_fallback(const struct ln_n58_initial_witness *d,const uint8_t *v){
    const uint8_t *selected=volume.contexts[d->ce];
    unsigned limit=get16(v+0x696),pool=get16(v+0x698),cursor=get16(v+22),ring=d->next_context_row/128u;
    /* Earlier contexts may expose a smaller virtual domain. Check every
     * mapping slot even outside it. Such a context cannot add any direct
     * endpoint above the selected usable bound or inside the spare pool. */
    if(limit<=23u||limit>usable||pool!=get16(selected+0x698)||pool<usable||pool>=blocks||
       blocks-pool>820u||cursor>d->spare_slot||d->spare_slot>=blocks-pool||
       pool+d->spare_slot!=d->spare_physical||get16(v+0x26+2u*d->spare_slot)!=0xfff0u||
       !same(v+0x68e,selected+0x68e,8)||get32(v)>get32(selected))return false;
    for(unsigned off=0x18;off<0x26;off+=2)if(get16(v+off))return false;
    uint8_t sources[1024]={0};bool ring_redirected=false;
    for(unsigned n=0;n<blocks-pool;n++){
        unsigned vb=get16(v+0x26+2u*n);
        if(vb==0xffffu)continue;
        if(vb==0xfff0u){if(n<cursor)return false;continue;}
        if(n>=cursor||vb>=blocks||vb==d->virtual_block||vb==d->spare_physical||
           (sources[vb/8u]&(1u<<(vb%8u))))return false;
        sources[vb/8u]|=(uint8_t)(1u<<(vb%8u));if(vb==ring)ring_redirected=true;
    }
    for(unsigned n=0;n<cursor;n++)if(get16(v+0x26+2u*n)!=0xffffu&&
        (sources[(pool+n)/8u]&(1u<<((pool+n)%8u))))return false;
    return ring_redirected;
}
static bool relocation_ring(struct ln_n58_relocation_work *w){
    if(w->index>=512u)return relocation_fail(w,9);
    const struct ln_n58_initial_witness *d=&w->draft;const uint8_t *selected=w->selected[d->ce].data;
    unsigned slot=w->index/128u,index=w->index%128u,row=get16(selected+0x68eu+2u*slot)*128u+index;
    unsigned group=w->index/8u;uint8_t hash[32];
    if(slot>=4u||!relocation_pair(w,d->ce,row))return relocation_fail(w,9);
    relocation_hash(volume.raw,d->physical_bytes,hash);relocation_words(&w->census,&row,1);ln_sha256_update(&w->census,hash,32);
    if(!(index&7u)){
        copy(w->group_hash,hash,32);w->group_blank=erased(volume.raw,d->physical_bytes);
        copy(w->ring_sha256[group],hash,32);
        if(!index)copy(w->zero_hash[slot],hash,32);
        if(!w->group_blank){
            if(!relocation_context(w,d->ce,row)||!relocation_fallback(d,volume.data))return relocation_fail(w,9);
            unsigned counter=get32(volume.data+4);
            for(unsigned i=0;i<group;i++)if(w->counters[i]==counter)return relocation_fail(w,9);
            w->counters[group]=counter;w->groups++;
            if(row==d->old_context_row){
                if(!same(volume.data,selected,4096)||!same(volume.raw,w->selected[d->ce].metadata,10))return relocation_fail(w,9);
                w->selected_rows++;
            }
            if(!index&&row/128u<200u&&row/128u!=d->next_context_row/128u&&(!w->seed_row||w->seed_row>row))
                w->seed_row=row;
        }
    }else if(!same(hash,w->group_hash,32))return relocation_fail(w,9);
    if(++w->index!=512u)return true;
    unsigned minimum=get32(selected+4);
    if(!w->seed_row||w->selected_rows!=1u)return relocation_fail(w,10);
    /* Erasing the strictly inactive destination removes none of the unique
     * selected minimum or the surviving seed. Other CEs' selected images and
     * the globally newest triplet are identical before and after that erase. */
    for(unsigned i=0;i<64;i++)if(w->counters[i]&&(w->counters[i]<minimum||w->counters[i]-minimum>=0x80000000u))
        return relocation_fail(w,10);
    w->draft.retained_seed_row=w->seed_row;w->index=128u;w->phase=LN_N58_RELOCATION_SEED;return true;
}
static bool relocation_seed(struct ln_n58_relocation_work *w){
    struct ln_n58_initial_witness *d=&w->draft;unsigned row=w->index,pb=row/128u,slot=0;
    const uint8_t *selected=w->selected[d->ce].data;
    if(row<128u||row>w->seed_row+7u||(row%128u)>=8u||!relocation_pair(w,d->ce,row))return relocation_fail(w,10);
    while(slot<4u&&get16(selected+0x68eu+2u*slot)!=pb)slot++;
    uint8_t hash[32];relocation_hash(volume.raw,d->physical_bytes,hash);
    if(slot<4u){
        if(!same(hash,w->zero_hash[slot],32))return relocation_fail(w,10);
    }else if(!erased(volume.raw,d->physical_bytes))return relocation_fail(w,10);
    /* Replay the native seed search up to the first complete surviving
     * group. A nonempty outside-roster witness before it is unsupported. */
    relocation_words(&w->census,&row,1);ln_sha256_update(&w->census,hash,32);
    if(row==w->seed_row+7u){
        ln_sha256_finish(&w->census,w->census_sha256);w->index=0;w->phase=LN_N58_RELOCATION_SPARE;
        relocation_domain(&w->spare,"LNN4SPR1");
        const uint32_t words[]={d->ce,d->spare_physical,d->physical_bytes,128};relocation_words(&w->spare,words,4);
    }else w->index=(row%128u==7u)?(pb+1u)*128u:row+1u;
    return true;
}
static bool relocation_spare(struct ln_n58_relocation_work *w){
    struct ln_n58_initial_witness *d=&w->draft;unsigned row=d->spare_physical*128u+w->index;
    if(w->index>=128u||!relocation_pair(w,d->ce,row))return relocation_fail(w,11);
    uint8_t hash[32];relocation_hash(volume.raw,d->physical_bytes,hash);
    relocation_words(&w->spare,&row,1);ln_sha256_update(&w->spare,hash,32);
    if(++w->index!=128u)return true;
    ln_sha256_finish(&w->spare,d->binding[LN_N58_WITNESS_SPARE_PREIMAGE]);
    relocation_domain(&w->source,"LNN4SRC1");
    const uint32_t source[]={d->ce,d->old_physical,d->physical_bytes,128};relocation_words(&w->source,source,4);
    relocation_domain(&w->logical,"LNN4LOG1");
    const uint32_t logical[]={d->logical_block,512,4096,4};relocation_words(&w->logical,logical,4);
    w->index=0;w->phase=LN_N58_RELOCATION_LOGICAL;return true;
}
static void relocation_draft_seal(const struct ln_n58_relocation_work *w,uint8_t out[32]){
    struct ln_sha256 h;relocation_domain(&h,"LNN4DRF1");
    ln_sha256_update(&h,(const uint8_t *)&w->draft,sizeof(w->draft));
    ln_sha256_update(&h,(const uint8_t *)&w->sequence.step[0].prepared,sizeof(w->sequence.step[0].prepared));
    ln_sha256_update(&h,w->initial_input_sha256,32);ln_sha256_update(&h,w->census_sha256,32);
    ln_sha256_update(&h,w->ring_sha256[0],sizeof(w->ring_sha256));
    const uint32_t words[]={w->epoch,w->reads,w->maximum,w->sequence.count};
    relocation_words(&h,words,4);ln_sha256_finish(&h,out);
}
static bool relocation_logical(struct ln_n58_relocation_work *w){
    struct ln_n58_initial_witness *d=&w->draft;
    unsigned lpn=d->logical_block*512u+w->index,vb,page,pb,ce=w->index%4u;uint32_t boundary;
    if(w->index>=512u||select_page(lpn,&vb,&page,&boundary)!=1u||vb!=d->virtual_block||page!=w->index||
       boundary!=w->closing_usn||!resolve(ce,vb,&pb)||ln_n58_factory_bbt_excluded(factory+ce,pb)||
       (ce==d->ce&&pb!=d->old_physical))return relocation_fail(w,12);
    unsigned row=pb*128u+page/4u;
    if(!relocation_pair(w,ce,row)||!relocation_page(ce))return relocation_fail(w,12);
    unsigned usn=get32(volume.raw+4);
    if(!usn||usn>boundary||w->maximum-usn>=0x80000000u||get32(volume.raw)!=lpn||
       volume.raw[8]!=255u||(volume.raw[9]!=0x40u&&volume.raw[9]!=0x41u)||
       (w->index==511u&&(usn!=boundary||volume.raw[9]!=0x41u)))return relocation_fail(w,12);
    copy(w->projection,volume.data,4096);
    /* Refill the ordinary logical cache independently, and compare the whole
     * page plus its provenance with the two pristine physical acquisitions. */
    struct ln_n58_volume_source s;uint8_t sector[512];cache_valid=false;
    uint32_t status=ln_n58_volume_read512_source(lpn*8u,w->epoch,sector,&s);w->reads++;w->last_status=last_hardware;
    if(status!=1u||!relocation_live(w->epoch)){
        w->unsafe_latched|=last_hardware!=1u;
        return relocation_fail(w,12);
    }
    if(decoded_bits||s.epoch!=w->epoch||s.lpn!=lpn||s.ce!=ce||s.row!=row||s.offset||s.bytes!=512u||
       s.sequence!=usn||!same(w->raw,volume.raw,d->physical_bytes)||!same(sector,w->projection,512)||
       !same(w->projection,volume.scratch.cache,4096))return relocation_fail(w,12);
    uint8_t hash[32];relocation_hash(w->projection,4096,hash);relocation_words(&w->logical,&lpn,1);
    ln_sha256_update(&w->logical,w->raw,10);ln_sha256_update(&w->logical,hash,32);
    if(ce==d->ce){
        relocation_hash(w->raw,d->physical_bytes,hash);relocation_words(&w->source,&row,1);ln_sha256_update(&w->source,hash,32);
    }
    if(++w->index!=512u)return true;
    ln_sha256_finish(&w->source,d->binding[LN_N58_WITNESS_SOURCE_PAGES]);
    ln_sha256_finish(&w->logical,d->binding[LN_N58_WITNESS_LOGICAL_SOURCE]);
    struct ln_sha256 h;relocation_domain(&h,"LNN4OWN1");
    const uint32_t fields[]={d->ce,d->virtual_block,d->old_physical,d->logical_block,d->closing_sequence,
        d->spare_slot,d->spare_physical,d->old_context_row,d->next_context_row,d->retained_seed_row,w->groups};
    relocation_words(&h,fields,11);ln_sha256_update(&h,w->census_sha256,32);
    ln_sha256_update(&h,w->in.admission+112,320); /* map, free audit, VFL and factory digests */
    ln_sha256_update(&h,w->in.placement+288,32);ln_sha256_finish(&h,d->binding[LN_N58_WITNESS_OWNERSHIP]);
    relocation_draft_seal(w,w->draft_sha256);
    w->phase=LN_N58_RELOCATION_DRAFT;w->index=0;return true;
}
bool ln_n58_volume_relocation_poll(struct ln_n58_relocation_work *w){
    if(!w||relocation_reader!=w||w->unsafe_latched||w->phase==LN_N58_RELOCATION_FAILED)return false;
    if(!relocation_live(w->epoch))return relocation_fail(w,2);
    switch(w->phase){
    case LN_N58_RELOCATION_RECOVERY:return relocation_recovery(w);
    case LN_N58_RELOCATION_SELECTED:return relocation_selected(w);
    case LN_N58_RELOCATION_RINGS:return relocation_ring(w);
    case LN_N58_RELOCATION_SEED:return relocation_seed(w);
    case LN_N58_RELOCATION_SPARE:return relocation_spare(w);
    case LN_N58_RELOCATION_LOGICAL:return relocation_logical(w);
    case LN_N58_RELOCATION_DRAFT:return true;
    default:return relocation_fail(w,2);
    }
}
/* Validate the retained layout before calling this helper for its slice and map sizes. */
static bool relocation_outputs_separate(const struct ln_n58_relocation_inputs *in,
    const struct ln_n58_relocation_files *files,const struct ln_n58_relocation_result *result){
    const void *p[]={in->root,in->installation,in->capture,
        in->reference,in->pins,in->map,in->placement,in->admission,in->parameters,in->initializer_build_id,
        in->boot_sha256,in->capture->slices,in->chip_ids};
    const unsigned size[]={sizeof(*in->root),sizeof(*in->installation),sizeof(*in->capture),sizeof(*in->reference),
        sizeof(*in->pins),in->reference->bytes,352,1024,512,32,128,in->capture->capacity*sizeof(*in->capture->slices),64};
    for(unsigned i=0;i<13;i++)if(!source_separate(result,sizeof(*result),p[i],size[i])||
       !source_separate(files,sizeof(*files),p[i],size[i]))return false;
    return true;
}
bool ln_n58_volume_relocation_finish(struct ln_n58_relocation_work *w,const struct ln_n58_relocation_files *files,
    struct ln_n58_relocation_result *result){
    if(!w||relocation_reader!=w||w->phase!=LN_N58_RELOCATION_DRAFT||w->unsafe_latched||!files||!result||
       (((uintptr_t)files|(uintptr_t)result)&3u)||!source_destination(result,sizeof(*result))||
       !source_separate(w,sizeof(*w),result,sizeof(*result))||!source_separate(w,sizeof(*w),files,sizeof(*files))||
       !source_separate(files,sizeof(*files),result,sizeof(*result)))return false;
    struct ln_n58_relocation_inputs retained=w->in;
    if(!relocation_layout(w,&retained))return relocation_fail(w,13);
    if(!relocation_outputs_separate(&retained,files,result))return false;
    const struct ln_n58_relocation_inputs *in=&retained;
    uint8_t binding[32];
    relocation_draft_seal(w,binding);
    if(!same(binding,w->draft_sha256,32)||!relocation_bind(w,binding)||!same(binding,w->initial_input_sha256,32))
        return relocation_fail(w,13);
    struct ln_n58_relocation_files check=*files;
    if(!ln_n58_relocation_files_seal(&check)||!same(check.seal,files->seal,32)||
       !same(check.inventory_sha256,files->inventory_sha256,32)||check.epoch!=w->epoch||
       check.mount_epoch!=in->mount_epoch||!same(check.proposal_sha256,in->placement+64,32)||
       !same(check.mount_nonce,in->capture->policy.mount_nonce,32)||!same(check.initializer_build_id,in->initializer_build_id,32)||
       check.file[3].bytes!=in->installation->recovery_bytes||!same(check.file[3].sha256,in->installation->recovery_sha256,32))
        return relocation_fail(w,14);
    struct ln_n58_initial_witness final=w->draft;
    copy(final.binding[LN_N58_WITNESS_FILES],check.inventory_sha256,32);
    struct ln_sha256 h;uint8_t hash[32];relocation_domain(&h,"LNN4INI1");
    ln_sha256_update(&h,in->initializer_build_id,32);relocation_hash(in->parameters,512,hash);ln_sha256_update(&h,hash,32);
    ln_sha256_update(&h,final.binding[LN_N58_WITNESS_INSTALLATION],32);ln_sha256_update(&h,check.proposal_sha256,32);
    ln_sha256_finish(&h,final.binding[LN_N58_WITNESS_INITIALIZER]);
    if(!ln_n58_initial_witness_valid(&final)||w->sequence.count!=1u||
       !ln_n58_vfl_prepared_valid(&w->sequence.step[0].prepared)||!relocation_live(w->epoch))return relocation_fail(w,15);
    result->witness=final;result->successor=w->sequence.step[0].prepared;
    result->epoch=w->epoch;result->reads=w->reads;result->maximum=w->maximum;copy(result->census_sha256,w->census_sha256,32);
    w->phase=LN_N58_RELOCATION_COMPLETE;relocation_reader=0;return true;
}
