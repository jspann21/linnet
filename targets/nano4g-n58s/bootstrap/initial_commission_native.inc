/* Included by the mapper only for the isolated commissioning role. All IO
 * remains native, serialized and phase-bound; no caller-selected raw command,
 * saved receipt, cold intent or observed-FF page supplies a write lease. */
#include "volume_initial_commission.h"
#include "initial_intents.h"
#include "initial_successor.h"
#include "recovery_file.h"
#include "nand_write.h"
#include "services/storage/storage.h"

enum commission_phase {
    IC_OFF,IC_INTENTS,IC_RING_PREIMAGE,IC_SPARE_PREIMAGE,IC_ERASE_SPARE,IC_ERASE_RING,
    IC_CLONE,IC_PREPUBLICATION_RINGS,IC_PREPUBLICATION_SEED,IC_PREPUBLICATION_SELECTED,IC_PREPUBLICATION_BOOT,
    IC_SUCCESSOR,IC_DISCOVER,IC_POST_MAPPING,IC_POST_SELECTED,IC_POST_CLONE,
    IC_POST_LOGICAL,IC_POST_RFILE,IC_POST_RECOVERY,IC_POST_FILES_MOUNT,IC_POST_FILES_OPEN,
    IC_POST_FILES_READ,IC_POST_BOOT,IC_RETIRE,IC_DONE,IC_FAILED
};
static struct {
    struct ln_n58_relocation_work *reader;
    const struct ln_n58_relocation_result *result;
    struct ln_n58_relocation_files files;
    struct ln_n58_initial_intents intents;
    struct ln_n58_initial_clone clone;
    struct ln_n58_initial_successor successor;
    struct ln_n58_vfl_prepared prepared;
    struct ln_n58_initial_clone_read input[4];
    struct ln_n58_recovery_file rfile;
    struct ln_n58_recovery_slice slices[1024];
    uint8_t map[LN_N58_RECOVERY_MAP_MAX];
    struct ln_fat32 fat;
    struct ln_fat32_file file;
    struct ln_sha256 hash,logical;
    _Alignas(32) uint8_t raw[4][4352],encoded[4352],decoded[4096],buffer[4096];
    uint8_t prefix[126u*1536u],frame[1536],mapper_sha256[32],ids[64];
    uint64_t partition,sectors;
    uint32_t phase,error,epoch,sequence,index,status,erase_attempts,retired,proof_member;
    uint32_t file_index,file_offset,file_chunk,boot_ce;
    bool unsafe,complete,pending,retire_started;
} commissioning __attribute__((section(".recovery_native"),aligned(32)));
_Static_assert(sizeof(commissioning)<0x80000u,"Commissioning workspace budget");
static bool commission_output_separate(const void *out,unsigned bytes){
    return source_separate(out,bytes,&commissioning,sizeof(commissioning))&&
        source_separate(out,bytes,&commission_started,sizeof(commission_started))&&
        source_separate(out,bytes,&commission_mapper_begin,sizeof(commission_mapper_begin));
}

static bool commission_fail(unsigned why,bool unsafe){
    if(!commissioning.error)commissioning.error=why;
    commissioning.unsafe|=unsafe||!ln_n58_nand_dma_idle();
    commissioning.phase=IC_FAILED;boot_program_failed=true;
    boot_program_unsafe|=commissioning.unsafe;
    return false;
}
static bool commission_live(void){
    return commission_started&&!commissioning.complete&&!commissioning.error&&!commissioning.unsafe&&
        commissioning.phase!=IC_FAILED&&phase==READY&&!error&&
        provenance_epoch==commissioning.epoch&&boot_program_owner==&commissioning&&
        boot_program_role==BOOT_OWNER_COMMISSION&&!boot_program_failed&&!boot_program_unsafe&&
        !raw_source_owner&&!raw_source_unsafe&&ln_n58_nand_dma_idle()&&
        ln_storage_initial_commission_frozen(commissioning.reader,commissioning.reader->epoch,
            commissioning.reader->in.mount_epoch);
}
static void commission_mapper_digest(uint8_t out[32]){
    struct ln_sha256 h;relocation_domain(&h,"LNN4ICM1");
    const uint32_t words[]={banks,blocks,spare,usable,sbpages,control.commit_page,control.commit_usn,
        recovery.maximum,nlogs,recovery.free_count};relocation_words(&h,words,10);
    ln_sha256_update(&h,control_context,4096);ln_sha256_update(&h,(const uint8_t *)control.controls,sizeof(control.controls));
    ln_sha256_update(&h,(const uint8_t *)volume.base,(usable-23u)*sizeof(volume.base[0]));
    ln_sha256_update(&h,(const uint8_t *)volume.sequence,(usable-23u)*sizeof(volume.sequence[0]));
    for(unsigned n=0;n<nlogs;n++){
        ln_sha256_update(&h,(const uint8_t *)&volume.logs[n].block,4);
        ln_sha256_update(&h,(const uint8_t *)volume.logs[n].offset,sbpages*sizeof(volume.logs[n].offset[0]));
        ln_sha256_update(&h,(const uint8_t *)volume.logs[n].sequence,sbpages*sizeof(volume.logs[n].sequence[0]));
    }
    ln_sha256_update(&h,(const uint8_t *)recovery.map,(usable-23u)*sizeof(recovery.map[0]));
    ln_sha256_update(&h,recovery.owner,usable);
    for(unsigned n=0;n<recovery.free_count;n++){
        uint32_t v[5]={recovery.free[n],0,0,0,0};
        for(unsigned ce=0;ce<4;ce++){unsigned pb=0;(void)resolve(ce,recovery.free[n],&pb);v[ce+1]=pb;}
        relocation_words(&h,v,5);
    }
    ln_sha256_finish(&h,out);
}
static bool commission_read(unsigned ce,unsigned row,unsigned slot){
    if(!commission_live()||slot>=4u||ce>=4u||row>=blocks*128u||
       commissioning.sequence>=UINT32_MAX-1u)return commission_fail(1,false);
    cache_valid=false;commissioning.status=ln_n58_nand_raw_window(ce,row,volume.raw);
    last_hardware=commissioning.status;
    if(commissioning.status!=1u||!ln_n58_nand_dma_idle())return commission_fail(2,true);
    copy(commissioning.raw[slot],volume.raw,4096u+spare);
    commissioning.input[slot]=(struct ln_n58_initial_clone_read){.raw=commissioning.raw[slot],
        .ce=ce,.row=row,.sequence=++commissioning.sequence,.status=LN_N58_CLONE_READ_IDLE};
    return true;
}
static bool commission_pair(unsigned ce,unsigned row,unsigned slot){
    return commission_read(ce,row,slot)&&commission_read(ce,row,slot+1u)&&
        (same(commissioning.raw[slot],commissioning.raw[slot+1u],4096u+spare)||commission_fail(3,false));
}
static bool commission_program(unsigned ce,unsigned row,const uint8_t *encoded,const uint8_t digest[32]){
    if(!commission_live()||!ce||ce>=4u)return commission_fail(4,false);
    cache_valid=false;
    commissioning.status=ln_n58_nand_write_page_fenced(ce,row,encoded,4096u+spare,volume.data,volume.raw,digest);
    return commissioning.status==1u&&ln_n58_nand_dma_idle()?true:commission_fail(5,!ln_n58_nand_dma_idle());
}
static bool commission_erase(unsigned ce,unsigned pb){
    if(!commission_live()||!ce||ce>=4u)return commission_fail(6,false);
    cache_valid=false;
    commissioning.status=ln_n58_nand_erase_owned_block(ce,pb,4096u+spare,volume.raw);
    return commissioning.status==1u&&ln_n58_nand_dma_idle()?true:commission_fail(7,!ln_n58_nand_dma_idle());
}
/* No native caller can adopt result bytes without the actual completed reader
 * and its retained native bindings in this same mapper/installation lifetime. */
static bool commission_plan_current(struct ln_n58_relocation_work *w,
    const struct ln_n58_relocation_files *files,const struct ln_n58_relocation_result *result){
    if(!w||!files||!result||relocation_reader||((uintptr_t)w&7u)||
       (((uintptr_t)files|(uintptr_t)result)&3u)||
       !source_destination(w,sizeof(*w))||!source_destination(files,sizeof(*files))||
       !source_destination(result,sizeof(*result))||
       !source_separate(w,sizeof(*w),files,sizeof(*files))||
       !source_separate(w,sizeof(*w),result,sizeof(*result))||
       !source_separate(files,sizeof(*files),result,sizeof(*result))||
       w->phase!=LN_N58_RELOCATION_COMPLETE||w->unsafe_latched||w->error||
       !relocation_live(w->epoch)||!ln_storage_initial_commission_frozen(w,w->epoch,w->in.mount_epoch))
        return false;
    struct ln_n58_relocation_inputs retained=w->in;
    if(!relocation_layout(w,&retained)||!relocation_outputs_separate(&retained,files,result))return false;
    uint8_t hash[32],bound[32];relocation_draft_seal(w,hash);
    if(!same(hash,w->draft_sha256,32)||!relocation_bind(w,bound)||!same(bound,w->initial_input_sha256,32)||
       result->epoch!=w->epoch||result->reads!=w->reads||result->maximum!=w->maximum||
       !same(result->census_sha256,w->census_sha256,32)||
       !same((const uint8_t *)&result->successor,(const uint8_t *)&w->sequence.step[0].prepared,sizeof(result->successor)))return false;
    struct ln_n58_relocation_files f=*files;
    if(!ln_n58_relocation_files_seal(&f)||!same((const uint8_t *)&f,(const uint8_t *)files,sizeof(f))||
       f.epoch!=w->epoch||f.mount_epoch!=w->in.mount_epoch||
       !same(f.proposal_sha256,w->in.placement+64,32)||
       !same(f.mount_nonce,w->in.capture->policy.mount_nonce,32)||
       !same(f.initializer_build_id,w->in.initializer_build_id,32))return false;
    struct ln_n58_initial_witness expected=w->draft;
    copy(expected.binding[LN_N58_WITNESS_FILES],f.inventory_sha256,32);
    struct ln_sha256 h;relocation_domain(&h,"LNN4INI1");ln_sha256_update(&h,f.initializer_build_id,32);
    relocation_hash(w->in.parameters,512,hash);ln_sha256_update(&h,hash,32);
    ln_sha256_update(&h,expected.binding[LN_N58_WITNESS_INSTALLATION],32);
    ln_sha256_update(&h,f.proposal_sha256,32);ln_sha256_finish(&h,expected.binding[LN_N58_WITNESS_INITIALIZER]);
    return ln_n58_initial_witness_valid(&expected)&&same((const uint8_t *)&expected,
        (const uint8_t *)&result->witness,sizeof(expected));
}
bool ln_n58_volume_initial_commission_begin(struct ln_n58_relocation_work *w,
    const struct ln_n58_relocation_files *files,const struct ln_n58_relocation_result *result,
    uint64_t partition,uint64_t sectors){
    if(commission_started||!commission_plan_current(w,files,result)||!sectors||
       partition<(uint64_t)w->in.root->state.media_first_page*8u||
       partition>UINT32_MAX||sectors>UINT32_MAX-partition||
       partition+sectors>((uint64_t)w->in.root->state.media_first_page+w->in.root->state.media_pages)*8u)return false;
    commission_started=true;__builtin_memset(&commissioning,0,sizeof(commissioning));
    commissioning.reader=w;commissioning.result=result;commissioning.files=*files;
    commissioning.partition=partition;commissioning.sectors=sectors;commissioning.epoch=w->epoch;
    commissioning.sequence=w->reads;
    commission_mapper_digest(commissioning.mapper_sha256);
    boot_program_owner=&commissioning;boot_program_epoch=w->epoch;boot_program_mask=6u;
    boot_program_role=BOOT_OWNER_COMMISSION;
    if(!ln_n58_initial_intents_begin(&commissioning.intents,&result->witness,w->epoch,
        w->in.boot_sha256,w->in.root->state.apple_sha256,w->in.root->state.apple_bytes,
        commissioning.prefix,sizeof(commissioning.prefix)))return commission_fail(8,false);
    commissioning.phase=IC_INTENTS;return true;
}
/* Each CPU controller consumes its attempt before these private callbacks.
 * No function below accepts an address or encoded frame from USB. */
static bool commission_intent_step(void){
    struct ln_n58_initial_intents *s=&commissioning.intents;
    unsigned ce=s->member+1u,row=s->index,old=s->phase;
    if(old==LN_N58_INTENTS_ERASE_READY){
        if(!ln_n58_initial_intents_prepare_erase(s,commissioning.epoch)||!commission_erase(ce,0))return commission_fail(9,s->unsafe_latched);
        return ln_n58_initial_intents_erase_result(s,commissioning.epoch,commissioning.status,true)||commission_fail(9,s->unsafe_latched);
    }
    if(old==LN_N58_INTENTS_PREFIX_STATUS||old==LN_N58_INTENTS_RECORD_STATUS){
        if(!commission_program(ce,row,s->encoded,s->encoded_sha256))return false;
        return ln_n58_initial_intents_program_result(s,commissioning.epoch,commissioning.status,true)||commission_fail(10,s->unsafe_latched);
    }
    bool prefix=old==LN_N58_INTENTS_PREFIX||old==LN_N58_INTENTS_PREFIX_VERIFY;
    if(prefix&&!commission_pair(3,row,0))return false;
    if(old==LN_N58_INTENTS_SOURCE)ce=3;
    if(old==LN_N58_INTENTS_FINAL)ce=s->final_ce;
    if(!commission_pair(ce,row,prefix?2u:0u))return false;
    return ln_n58_initial_intents_observe(s,commissioning.epoch,commissioning.input,prefix?4u:2u)||commission_fail(11,s->unsafe_latched);
}
static bool commission_clone_step(void){
    struct ln_n58_initial_clone *s=&commissioning.clone;unsigned row=s->index;
    if(s->phase==LN_N58_CLONE_STATUS){
        if(!commission_program(s->plan.ce,s->plan.spare_physical*128u+row,
            commissioning.raw[0],s->source_page_sha256[row]))return false;
        return ln_n58_initial_clone_program_result(s,commissioning.epoch,commissioning.status,true)||commission_fail(12,s->unsafe_latched);
    }
    bool ring=s->phase==LN_N58_CLONE_RING_FF;
    if(!ring&&!commission_pair(s->plan.ce,s->plan.old_physical*128u+row,0))return false;
    unsigned destination=ring?s->plan.next_context_row/128u:s->plan.spare_physical;
    if(!commission_pair(s->plan.ce,destination*128u+row,ring?0u:2u))return false;
    return ln_n58_initial_clone_observe(s,commissioning.epoch,commissioning.input,ring?2u:4u)||commission_fail(13,s->unsafe_latched);
}
static bool commission_successor_step(void){
    struct ln_n58_initial_successor *s=&commissioning.successor;
    if(s->phase==LN_N58_SUCCESSOR_STATUS){
        if(!commission_program(s->plan.ce,s->plan.next_context_row+s->index,s->encoded,s->encoded_sha256))return false;
        return ln_n58_initial_successor_program_result(s,commissioning.epoch,commissioning.status,true)||commission_fail(14,s->unsafe_latched);
    }
    if(!commission_pair(s->plan.ce,s->plan.next_context_row+s->index,0))return false;
    return ln_n58_initial_successor_observe(s,commissioning.epoch,commissioning.input,2)||commission_fail(15,s->unsafe_latched);
}
static bool commission_ring_step(bool erased_destination){
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;
    unsigned index=commissioning.index,slot=index/128u,page=index%128u;
    if(index>=512u)return commission_fail(16,false);
    unsigned row=get16(commissioning.reader->selected[p->ce].data+0x68eu+2u*slot)*128u+page;
    if(!commission_pair(p->ce,row,0))return false;
    if(erased_destination&&row/128u==p->next_context_row/128u){
        if(!erased(commissioning.raw[0],p->physical_bytes))return commission_fail(16,false);
    }else{
        uint8_t hash[32];relocation_hash(commissioning.raw[0],p->physical_bytes,hash);
        if(!same(hash,commissioning.reader->ring_sha256[index/8u],32))return commission_fail(16,false);
    }
    commissioning.index++;return true;
}
static bool commission_seed_step(void){
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;
    unsigned row=commissioning.index,pb=row/128u,slot=0;
    if(row<128u||row>p->retained_seed_row+7u||row%128u>=8u||!commission_pair(p->ce,row,0))
        return commission_fail(17,commissioning.unsafe);
    const uint8_t *v=commissioning.reader->selected[p->ce].data;
    while(slot<4u&&get16(v+0x68eu+2u*slot)!=pb)slot++;
    if(pb==p->next_context_row/128u||slot==4u){
        if(!erased(commissioning.raw[0],p->physical_bytes))return commission_fail(17,false);
    }else{
        uint8_t hash[32];relocation_hash(commissioning.raw[0],p->physical_bytes,hash);
        if(!same(hash,commissioning.reader->zero_hash[slot],32))return commission_fail(17,false);
    }
    commissioning.index=row==p->retained_seed_row+7u?0u:row%128u==7u?(pb+1u)*128u:row+1u;
    return true;
}
static bool commission_selected_step(bool successor){
    if(commissioning.index>=32u)return commission_fail(18,false);
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;
    unsigned ce=commissioning.index/8u,page=commissioning.index%8u;
    const struct ln_n58_vfl_sequence_source *old=commissioning.reader->selected+ce;
    const uint8_t *data=successor&&ce==p->ce?commissioning.result->successor.data:old->data;
    const uint8_t *meta=successor&&ce==p->ce?commissioning.result->successor.metadata:old->metadata;
    unsigned row=successor&&ce==p->ce?p->next_context_row:old->row;
    if(!page&&!ln_n58_media_page_encode(data,meta,parity[ce],commissioning.encoded,p->physical_bytes))return commission_fail(18,false);
    if(!commission_pair(ce,row+page,0)||!same(commissioning.raw[0],commissioning.encoded,p->physical_bytes))
        return commission_fail(18,commissioning.unsafe);
    commissioning.index++;return true;
}
static bool commission_boot_expected(unsigned ce,unsigned row,bool clean){
    struct ln_n58_initial_intents *s=&commissioning.intents;
    if(row<s->plan.apple_prefix_rows)
        return ln_n58_boot_page_encode(s->prefix+row*1536u,commissioning.encoded,s->plan.physical_bytes);
    if(row==s->plan.apple_prefix_rows&&!clean){
        if(ce!=1u&&ce!=2u)return false;
        return ln_n58_initial_witness_encode(&s->plan,ce-1u,commissioning.frame)&&
            ln_n58_boot_page_encode(commissioning.frame,commissioning.encoded,s->plan.physical_bytes);
    }
    for(unsigned n=0;n<s->plan.physical_bytes;n++)commissioning.encoded[n]=255;
    return true;
}
static bool commission_boot_step(void){
    unsigned ce=commissioning.boot_ce,row=commissioning.index;
    if(ce>=4u||row>=128u||!commission_pair(ce,row,0))return commission_fail(19,commissioning.unsafe);
    if(ce==0u||ce==3u)ln_sha256_update(&commissioning.hash,commissioning.raw[0],4096u+spare);
    else if(!commission_boot_expected(ce,row,(commissioning.retired&(1u<<(ce-1u)))!=0)||
        !same(commissioning.raw[0],commissioning.encoded,4096u+spare))return commission_fail(19,false);
    if(++commissioning.index==128u){
        if(ce==0u||ce==3u){
            uint8_t hash[32];ln_sha256_finish(&commissioning.hash,hash);
            if(!same(hash,commissioning.intents.boot_sha256[ce],32))return commission_fail(19,false);
        }
        commissioning.index=0;commissioning.boot_ce++;ln_sha256_init(&commissioning.hash);
    }
    return true;
}
static void commission_boot_begin(unsigned next){
    commissioning.phase=next;commissioning.index=commissioning.boot_ce=0;ln_sha256_init(&commissioning.hash);
}
static bool commission_post_mapping(void){
    struct ln_n58_relocation_work *w=commissioning.reader;
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;
    uint8_t evidence[1024],hash[32],ids[64];struct ln_n58_initial_quarantine_target target;
    if(!ln_n58_volume_evidence(commissioning.epoch,evidence)||
       !same(evidence+24,w->in.admission+24,88)||!same(evidence+304,w->in.admission+304,128)||
       !same(evidence+464,w->in.admission+464,12u*recovery.free_count)||
       ln_n58_initial_quarantine_candidate(w->in.root,&target)!=LN_N58_INITIAL_QUARANTINE_CANDIDATE||
       !quarantine_pool(commissioning.epoch,&target,w->in.pins,true)||
       ln_n58_initial_quarantine_replacement(&target,vfl_selected[p->ce].data,factory+p->ce,usable)!=p->spare_physical)
        return commission_fail(20,false);
    for(unsigned ce=0;ce<4;ce++){
        const struct ln_n58_vfl_snapshot *v=vfl_selected+ce;
        const uint8_t *data=ce==p->ce?commissioning.result->successor.data:w->selected[ce].data;
        const uint8_t *meta=ce==p->ce?commissioning.result->successor.metadata:w->selected[ce].metadata;
        unsigned row=ce==p->ce?p->next_context_row:w->selected[ce].row;
        if(!ln_n58_vfl_snapshot_valid(v)||v->valid_mask!=255u||v->failed_mask||v->first_row!=row||
           !same(v->data,data,4096)||!same(v->metadata,meta,10))return commission_fail(20,false);
    }
    commission_mapper_digest(hash);if(!same(hash,commissioning.mapper_sha256,32))return commission_fail(20,false);
    ln_n58_nand_identify(commissioning.ids);ln_n58_nand_identify(ids);
    if(!ln_n58_nand_dma_idle()||!same(ids,commissioning.ids,64)||!same(ids,w->in.chip_ids,64))return commission_fail(21,true);
    return true;
}
static bool commission_post_clone(void){
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;unsigned n=commissioning.index;
    if(n>=128u||!commission_pair(p->ce,p->old_physical*128u+n,0)||
       !commission_pair(p->ce,p->spare_physical*128u+n,2))return commission_fail(22,commissioning.unsafe);
    uint8_t hash[32];relocation_hash(commissioning.raw[0],p->physical_bytes,hash);
    if(!same(hash,commissioning.clone.source_page_sha256[n],32)||
       !same(commissioning.raw[0],commissioning.raw[2],p->physical_bytes))return commission_fail(22,false);
    commissioning.index++;return true;
}
static void commission_logical_begin(void){
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;
    commissioning.phase=IC_POST_LOGICAL;commissioning.index=0;relocation_domain(&commissioning.logical,"LNN4LOG1");
    const uint32_t fields[]={p->logical_block,512,4096,4};relocation_words(&commissioning.logical,fields,4);
}
static bool commission_post_logical(void){
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;unsigned n=commissioning.index;
    unsigned lpn=p->logical_block*512u+n,vb,page,pb,ce=n%4u;uint32_t boundary;
    if(n>=512u||select_page(lpn,&vb,&page,&boundary)!=1u||vb!=p->virtual_block||page!=n||
       boundary!=p->closing_sequence||!resolve(ce,vb,&pb)||
       (ce==p->ce&&pb!=p->spare_physical)||ln_n58_factory_bbt_excluded(factory+ce,pb)||
       !commission_pair(ce,pb*128u+page/4u,0))return commission_fail(23,commissioning.unsafe);
    copy(commissioning.encoded,commissioning.raw[0],p->physical_bytes);
    if(ln_n58_media_page_decode(commissioning.encoded,p->physical_bytes,parity[ce],false,commissioning.decoded)!=0||
       get32(commissioning.raw[0])!=lpn)return commission_fail(23,false);
    struct ln_n58_volume_source source;cache_valid=false;
    uint32_t status=ln_n58_volume_read512_source(lpn*8u,commissioning.epoch,commissioning.buffer,&source);
    if(status!=1u||!commission_live())return commission_fail(24,last_hardware!=1u);
    uint32_t usn=get32(commissioning.raw[0]+4);
    if(decoded_bits||source.epoch!=commissioning.epoch||source.lpn!=lpn||source.ce!=ce||
       source.row!=pb*128u+page/4u||source.offset||source.bytes!=512u||source.sequence!=usn||
       !same(commissioning.raw[0],volume.raw,p->physical_bytes)||
       !same(commissioning.buffer,commissioning.decoded,512)||!same(volume.scratch.cache,commissioning.decoded,4096))
        return commission_fail(24,false);
    uint8_t hash[32];relocation_hash(commissioning.decoded,4096,hash);relocation_words(&commissioning.logical,&lpn,1);
    ln_sha256_update(&commissioning.logical,commissioning.raw[0],10);ln_sha256_update(&commissioning.logical,hash,32);
    if(++commissioning.index==512u){
        ln_sha256_finish(&commissioning.logical,hash);
        if(!same(hash,p->binding[LN_N58_WITNESS_LOGICAL_SOURCE],32))return commission_fail(24,false);
    }
    return true;
}
static bool commission_rfile_begin(void){
    const struct ln_n58_relocation_inputs *in=&commissioning.reader->in;
    /* Each postcondition captures the file afresh under the same frozen mapper.
     * The ordered read sequence identifies this pass. The reader separately
     * binds the active mapper epoch and rejects a repeated capture generation. */
    if(!ln_n58_recovery_file_proposal_begin(&commissioning.rfile,in->root,in->installation,
        in->capture->policy.mount_nonce,commissioning.sequence,commissioning.partition,commissioning.sectors,
        commissioning.slices,1024,commissioning.map))return commission_fail(25,false);
    commissioning.phase=IC_POST_RFILE;return true;
}
static bool commission_recovery_step(void){
    const struct ln_n58_relocation_inputs *in=&commissioning.reader->in;
    struct ln_n58_recovery_slice slice;
    if(commissioning.index>=in->capture->count||
       !ln_n58_recovery_map_slice(in->map,in->reference->bytes,commissioning.index,&slice)||
       !commission_pair(slice.ce,slice.row,0))return commission_fail(26,commissioning.unsafe);
    copy(commissioning.encoded,commissioning.raw[0],4096u+spare);
    if(ln_n58_media_page_decode(commissioning.encoded,4096u+spare,parity[slice.ce],false,commissioning.decoded)!=0)
        return commission_fail(26,false);
    ln_sha256_update(&commissioning.hash,commissioning.decoded+slice.offset,slice.bytes);
    if(++commissioning.index==in->capture->count){
        uint8_t hash[32];ln_sha256_finish(&commissioning.hash,hash);
        if(!same(hash,in->installation->recovery_sha256,32))return commission_fail(26,false);
    }
    return true;
}
static int commission_file_io(void *context,enum ln_fat32_io operation,uint64_t lba,uint8_t *data,uint32_t epoch){
    if(context!=&commissioning||operation!=LN_FAT32_READ||!commission_live()||epoch!=commissioning.epoch||
       lba<commissioning.partition||lba>=commissioning.partition+commissioning.sectors||lba>UINT32_MAX)return -1;
    struct ln_n58_volume_source source;
    if(ln_n58_volume_read512_source((uint32_t)lba,epoch,data,&source)!=1u){
        commission_fail(27,last_hardware!=1u);return -1;
    }
    return 1;
}
static bool commission_files_begin(void){
    const struct ln_fat32_config config={.io=commission_file_io,.context=&commissioning,
        .disk_sectors=(uint64_t)ln_n58_volume_pages()*8u,.writable=false};
    ln_fat32_init(&commissioning.fat,&config);commissioning.file_index=commissioning.file_offset=0;
    commissioning.pending=false;
    if(!ln_fat32_mount(&commissioning.fat,commissioning.partition,commissioning.sectors,commissioning.epoch))
        return commission_fail(28,false);
    commissioning.phase=IC_POST_FILES_MOUNT;return true;
}
static bool commission_file_open(void){
    char path[32]="/.LINNET/";const char *name=ln_n58_relocation_file_name(commissioning.file_index);
    if(!name)return commission_fail(29,false);
    unsigned i=0;do{path[9+i]=name[i];}while(name[i++]&&i<22u);
    if(!ln_fat32_open_readonly(&commissioning.fat,0,path,commissioning.epoch))return commission_fail(29,false);
    commissioning.phase=IC_POST_FILES_OPEN;return true;
}
static bool commission_files_poll(void){
    if(commissioning.phase==IC_POST_FILES_READ&&!commissioning.pending){
        if(commissioning.file_offset==commissioning.file.size){
            uint8_t hash[32];ln_sha256_finish(&commissioning.hash,hash);
            if(!same(hash,commissioning.files.file[commissioning.file_index].sha256,32))return commission_fail(30,false);
            if(++commissioning.file_index==9u){commission_boot_begin(IC_POST_BOOT);return true;}
            return commission_file_open();
        }
        commissioning.file_chunk=commissioning.file.size-commissioning.file_offset;
        if(commissioning.file_chunk>sizeof(commissioning.buffer))commissioning.file_chunk=sizeof(commissioning.buffer);
        if(!ln_fat32_read(&commissioning.fat,&commissioning.file,commissioning.file_offset,
            commissioning.buffer,commissioning.file_chunk,commissioning.epoch))return commission_fail(30,false);
        commissioning.pending=true;
    }
    int result=ln_fat32_poll(&commissioning.fat);if(!result)return true;
    if(result!=LN_FAT32_DONE)return commission_fail(31,false);
    if(commissioning.phase==IC_POST_FILES_MOUNT){
        if(commissioning.fat.mounted!=1u)return commission_fail(31,false);
        return commission_file_open();
    }
    if(commissioning.phase==IC_POST_FILES_OPEN){
        commissioning.file=commissioning.fat.file;
        if(commissioning.file.size!=commissioning.files.file[commissioning.file_index].bytes||
           commissioning.file.epoch!=commissioning.fat.epoch||(commissioning.file.attributes&0x19u))return commission_fail(31,false);
        commissioning.file_offset=0;commissioning.pending=false;ln_sha256_init(&commissioning.hash);
        commissioning.phase=IC_POST_FILES_READ;return true;
    }
    if(!commissioning.pending||commissioning.fat.transferred!=commissioning.file_chunk)return commission_fail(31,false);
    ln_sha256_update(&commissioning.hash,commissioning.buffer,commissioning.file_chunk);
    commissioning.file_offset+=commissioning.file_chunk;commissioning.pending=false;return true;
}
void ln_n58_volume_initial_commission_poll(void){
    if(!commission_started||commissioning.complete||commissioning.phase==IC_FAILED)return;
    if(commissioning.phase==IC_DISCOVER){
        if(boot_program_owner!=&commissioning||boot_program_role!=BOOT_OWNER_COMMISSION||
           boot_program_failed||boot_program_unsafe||!ln_n58_nand_dma_idle()||
           !ln_storage_initial_commission_frozen(commissioning.reader,commissioning.reader->epoch,
                commissioning.reader->in.mount_epoch)){
            commission_fail(32,true);return;
        }
        ln_n58_volume_poll();
        if(error||phase==FAILED){commission_fail(32,last_hardware!=1u);return;}
        if(phase==READY){
            if(provenance_epoch<=commissioning.epoch||provenance_epoch==UINT32_MAX){commission_fail(32,false);return;}
            commissioning.epoch=provenance_epoch;boot_program_epoch=provenance_epoch;
            commissioning.phase=IC_POST_MAPPING;
        }
        return;
    }
    if(!commission_live()){commission_fail(33,!ln_n58_nand_dma_idle());return;}
    const struct ln_n58_initial_witness *p=&commissioning.result->witness;
    switch(commissioning.phase){
    case IC_INTENTS:
        if(commissioning.intents.phase==LN_N58_INTENTS_READY){
            if(commissioning.intents.retired){commission_fail(34,false);return;}
            commissioning.index=0;commissioning.phase=IC_RING_PREIMAGE;
        }else (void)commission_intent_step();
        break;
    case IC_RING_PREIMAGE:
        if(!commission_ring_step(false))return;
        if(commissioning.index==512u){
            commissioning.index=0;relocation_domain(&commissioning.hash,"LNN4SPR1");
            const uint32_t fields[]={p->ce,p->spare_physical,p->physical_bytes,128};relocation_words(&commissioning.hash,fields,4);
            commissioning.phase=IC_SPARE_PREIMAGE;
        }
        break;
    case IC_SPARE_PREIMAGE:{
        unsigned row=p->spare_physical*128u+commissioning.index;
        if(commissioning.index>=128u||!commission_pair(p->ce,row,0)){commission_fail(35,commissioning.unsafe);return;}
        uint8_t hash[32];relocation_hash(commissioning.raw[0],p->physical_bytes,hash);
        relocation_words(&commissioning.hash,&row,1);ln_sha256_update(&commissioning.hash,hash,32);
        if(++commissioning.index==128u){
            ln_sha256_finish(&commissioning.hash,hash);
            if(!same(hash,p->binding[LN_N58_WITNESS_SPARE_PREIMAGE],32)){commission_fail(35,false);return;}
            commissioning.phase=IC_ERASE_SPARE;
        }break;
    }
    case IC_ERASE_SPARE:
        if(commissioning.erase_attempts){commission_fail(36,false);return;}
        commissioning.erase_attempts=1;
        if(commission_erase(p->ce,p->spare_physical))commissioning.phase=IC_ERASE_RING;
        break;
    case IC_ERASE_RING:
        if(commissioning.erase_attempts!=1u){commission_fail(36,false);return;}
        commissioning.erase_attempts|=2u;
        if(!commission_erase(p->ce,p->next_context_row/128u))return;
        if(!ln_n58_initial_clone_begin(&commissioning.clone,p,commissioning.epoch,commissioning.result->maximum)){
            commission_fail(37,false);return;
        }
        commissioning.clone.last_read_sequence=commissioning.sequence;
        commissioning.phase=IC_CLONE;break;
    case IC_CLONE:
        if(commissioning.clone.phase==LN_N58_CLONE_NEEDS_REINVENTORY){
            commissioning.index=0;commissioning.phase=IC_PREPUBLICATION_RINGS;
        }else (void)commission_clone_step();
        break;
    case IC_PREPUBLICATION_RINGS:
        if(!commission_ring_step(true))return;
        if(commissioning.index==512u){commissioning.index=128u;commissioning.phase=IC_PREPUBLICATION_SEED;}
        break;
    case IC_PREPUBLICATION_SEED:
        if(!commission_seed_step())return;
        if(!commissioning.index)commissioning.phase=IC_PREPUBLICATION_SELECTED;
        break;
    case IC_PREPUBLICATION_SELECTED:
        if(!commission_selected_step(false))return;
        if(commissioning.index==32u)commission_boot_begin(IC_PREPUBLICATION_BOOT);
        break;
    case IC_PREPUBLICATION_BOOT:
        if(!commission_boot_step())return;
        if(commissioning.boot_ce==4u){
            const struct ln_n58_vfl_retirement_step *step=commissioning.reader->sequence.step;
            if(!ln_n58_vfl_prepare_remap(commissioning.reader->selected[p->ce].data,
                commissioning.reader->selected[p->ce].metadata,factory+p->ce,&step->change,&commissioning.prepared)||
               !same((const uint8_t *)&commissioning.prepared,(const uint8_t *)&commissioning.result->successor,sizeof(commissioning.prepared))||
               !ln_n58_initial_successor_begin(&commissioning.successor,&commissioning.clone,
                    &commissioning.prepared,commissioning.epoch)){commission_fail(38,false);return;}
            commissioning.successor.last_read_sequence=commissioning.sequence;commissioning.phase=IC_SUCCESSOR;
        }break;
    case IC_SUCCESSOR:
        if(commissioning.successor.phase==LN_N58_SUCCESSOR_NEEDS_DISCOVERY){
            /* Keep the owner atomically retained across the private restart.
             * Public begin/abort cannot obtain this scoped foreground gate. */
            commissioning.phase=IC_DISCOVER;commission_mapper_begin=true;ln_n58_volume_begin();commission_mapper_begin=false;
            if(provenance_epoch!=commissioning.epoch+1u||phase==READY||error)commission_fail(39,false);
        }else (void)commission_successor_step();
        break;
    case IC_POST_MAPPING:
        if(!commission_post_mapping())return;
        commissioning.index=0;commissioning.phase=IC_POST_SELECTED;break;
    case IC_POST_SELECTED:
        if(!commission_selected_step(true))return;
        if(commissioning.index==32u){commissioning.index=0;commissioning.phase=IC_POST_CLONE;}
        break;
    case IC_POST_CLONE:
        if(!commission_post_clone())return;
        if(commissioning.index==128u)commission_logical_begin();
        break;
    case IC_POST_LOGICAL:
        if(!commission_post_logical())return;
        if(commissioning.index==512u)(void)commission_rfile_begin();
        break;
    case IC_POST_RFILE:
        ln_n58_recovery_file_poll(&commissioning.rfile);
        if(commissioning.rfile.unsafe_latched||commissioning.rfile.phase==LN_N58_RFILE_FAILED){
            commission_fail(40,commissioning.rfile.unsafe_latched);return;
        }
        if(commissioning.rfile.phase==LN_N58_RFILE_READY){
            const struct ln_n58_recovery_capture *original=commissioning.reader->in.capture;
            if(!commissioning.rfile.capture.complete||!commissioning.rfile.capture.provisional||
               commissioning.rfile.capture.count!=original->count||
               !same((const uint8_t *)commissioning.slices,(const uint8_t *)original->slices,
                    original->count*sizeof(original->slices[0]))){commission_fail(40,false);return;}
            commissioning.index=0;ln_sha256_init(&commissioning.hash);commissioning.phase=IC_POST_RECOVERY;
        }break;
    case IC_POST_RECOVERY:
        if(!commission_recovery_step())return;
        if(commissioning.index==commissioning.reader->in.capture->count)(void)commission_files_begin();
        break;
    case IC_POST_FILES_MOUNT:case IC_POST_FILES_OPEN:case IC_POST_FILES_READ:
        (void)commission_files_poll();break;
    case IC_POST_BOOT:
        if(!commission_boot_step())return;
        if(commissioning.boot_ce==4u){
            if(!commissioning.retire_started){
                if(!ln_n58_initial_intents_retire_begin(&commissioning.intents,&commissioning.successor,commissioning.epoch)){
                    commission_fail(41,false);return;
                }
                commissioning.retire_started=true;
            }
            commissioning.proof_member=commissioning.intents.member;
            commissioning.intents.last_read_sequence=commissioning.sequence;
            commissioning.phase=IC_RETIRE;
        }break;
    case IC_RETIRE:
        if(commissioning.intents.phase==LN_N58_INTENTS_READY){
            if(!commissioning.intents.retired||commissioning.retired!=3u||
               commissioning.intents.erased_mask!=3u||!ln_n58_nand_dma_idle()){
                commission_fail(42,false);return;
            }
            cache_valid=false;boot_program_owner=0;boot_program_epoch=0;boot_program_mask=0;boot_program_role=BOOT_OWNER_NONE;
            commissioning.complete=true;commissioning.phase=IC_DONE;
        }else{
            if(commissioning.intents.phase==LN_N58_INTENTS_ERASE_READY){
                if(commissioning.proof_member!=commissioning.intents.member){commissioning.phase=IC_POST_MAPPING;return;}
                commissioning.proof_member=UINT32_MAX;
            }
            if(!commission_intent_step())return;
            commissioning.retired=commissioning.intents.verified_mask;
        }break;
    default:commission_fail(43,false);break;
    }
}
void ln_n58_volume_initial_commission_status(uint32_t out[14]){
    if(!commission_started){for(unsigned n=0;n<14;n++)out[n]=0;return;}
    const uint32_t words[]={commissioning.phase,commissioning.error,commissioning.epoch,commissioning.sequence,
        commissioning.phase==IC_INTENTS||commissioning.phase==IC_RETIRE?commissioning.intents.phase:
        commissioning.phase==IC_CLONE?commissioning.clone.phase:commissioning.phase==IC_SUCCESSOR?commissioning.successor.phase:0,
        commissioning.index,commissioning.clone.attempts,commissioning.successor.verified_mask,commissioning.status,
        commissioning.erase_attempts,commissioning.retired,commissioning.unsafe,commissioning.file_index,commissioning.complete};
    for(unsigned n=0;n<14;n++)out[n]=words[n];
}
bool ln_n58_volume_initial_commission_return_ready(void){
    return (!commission_started||(commissioning.complete&&!commissioning.unsafe))&&ln_n58_nand_dma_idle();
}
