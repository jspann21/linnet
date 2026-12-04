#include "recovery_drain_controller.h"
#include "media_page.h"
#include "initial_quarantine.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"

bool ln_n58_drain_controller_prepare(const struct ln_n58_drain_reference *reference,const uint8_t *wire,
    const struct ln_n58_recovery_root *drain,const uint8_t context[4096],
    struct ln_n58_drain_controller_work *work){
    if(!work||!drain||!context||!ln_n58_drain_terminal2_context(reference,wire,work->expanded,sizeof work->expanded,
        &work->terminal,&work->view,work->records,work->context)||
       !ln_bytes_equal(context,work->context,sizeof work->context)||
       !ln_n58_drain_plan_matches(&work->view,drain,context))return false;

    const struct ln_n58_drain_terminal2_work *terminal=&work->terminal;
    const struct ln_n58_drain_legacy_layout *layout=&terminal->layout;
    const struct ln_n58_wal_baseline *base=&terminal->source.baseline;
    unsigned excluded=0;
    int policy=ln_n58_initial_quarantine_control(&terminal->source.root,work->view.init,
        &terminal->source.pins,base,&excluded);
    struct ln_n58_initial_quarantine_target suspect;
    if(policy<0||(policy&&
        (policy!=LN_N58_INITIAL_QUARANTINE_REQUIRED||
         ln_n58_initial_quarantine_candidate(&terminal->source.root,&suspect)!=LN_N58_INITIAL_QUARANTINE_CANDIDATE||
         (policy==LN_N58_INITIAL_QUARANTINE_CONTROL&&layout->control_block==excluded))))return false;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
    if(policy&&policy!=LN_N58_INITIAL_QUARANTINE_REMAPPED)return false;
    for(unsigned i=0;i<ln_read_le32(work->context+60);i++){
        const struct ln_n58_context_unit *unit=terminal->terminal_units+i;
        if(policy&&unit->ce==suspect.ce&&unit->block==suspect.physical_block)return false;
    }
#endif
    work->log_pages=0;
    for(unsigned n=0;n<512u;n++)
        work->log_pages+=(layout->difference[n>>3]>>(n&7u))&1u;
    if((layout->log_block==UINT32_MAX)!=(!work->log_pages)||
       (work->log_pages&&layout->log_block==layout->current_block))return false;
    unsigned bytes=drain->state.physical_bytes;
    struct ln_n58_drain_stage_plan *stage=&work->stage;
    *stage=(struct ln_n58_drain_stage_plan){.physical_bytes=bytes,.blocks=drain->state.physical_blocks,
        .targets=4,.pages=LN_N58_DRAIN_LEGACY_RECORDS};
    for(unsigned ce=0;ce<4;ce++){
        uint16_t physical;
        if(!ln_n58_wal_baseline_physical(base,ce,layout->control_block,&physical)||
           ln_n58_recovery_pins_protected(&terminal->source.pins,ce,physical*128u))return false;
        stage->target[ce]=(struct ln_n58_drain_stage_target){ce,physical};
        if(!ln_n58_wal_baseline_physical(base,ce,layout->old_block,work->old_group+ce)||
           !ln_n58_wal_baseline_physical(base,ce,layout->current_block,work->current_group+ce)||
           physical==work->old_group[ce]||physical==work->current_group[ce])return false;
        if(work->log_pages&&(!ln_n58_wal_baseline_physical(base,ce,layout->log_block,work->log_group+ce)||
           !work->log_group[ce]||work->log_group[ce]==physical||work->log_group[ce]==work->old_group[ce]||
           work->log_group[ce]==work->current_group[ce]||
           ln_n58_recovery_pins_protected(&terminal->source.pins,ce,work->log_group[ce]*128u)))return false;
        if(policy&&ce==suspect.ce&&
           (physical==suspect.physical_block||work->old_group[ce]==suspect.physical_block||
            work->current_group[ce]==suspect.physical_block||
            (work->log_pages&&work->log_group[ce]==suspect.physical_block)))return false;
    }
    for(unsigned ce=0;ce<4u;ce++)work->vfl_target[ce]=0;
    for(unsigned n=0;n<terminal->sequence.count;n++){
        const struct ln_n58_vfl_retirement_step *step=terminal->sequence.step+n;
        const struct ln_n58_vfl_prepared *p=&step->prepared;
        unsigned ce=step->ce,block=p->destination_row/128u;
        unsigned units=ln_read_le32(work->context+60);
        bool free_spare=false;
        if(!ln_n58_vfl_prepared_valid(p)||!block||block>=stage->blocks||!p->replacement_physical||
           p->replacement_physical>=stage->blocks||p->failed_physical==work->old_group[ce]||
           p->failed_physical==work->current_group[ce]||p->failed_physical==stage->target[ce].block||
           (work->log_pages&&p->failed_physical==work->log_group[ce])||
           ln_n58_recovery_pins_protected(&terminal->source.pins,ce,block*128u))return false;
        if(policy&&ce==suspect.ce&&
           (block==suspect.physical_block||p->failed_physical==suspect.physical_block||
            p->replacement_physical==suspect.physical_block))return false;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
        if(policy&&ce==suspect.ce&&!ln_n58_initial_quarantine_replacement(&suspect,p->data,base->work->factory+ce,
            base->usable))return false;
#endif
        for(unsigned j=0;j<units;j++){
            const struct ln_n58_context_unit *u=terminal->terminal_units+j;
            if(u->ce!=ce)continue;
            if(u->block==block)return false;
            if(u->role==LN_N58_CONTEXT_DATA&&u->block==p->replacement_physical&&
               u->virtual_block==step->change.virtual_block)free_spare=true;
        }
        if(!free_spare||ln_n58_recovery_pins_protected(&terminal->source.pins,ce,p->failed_physical*128u))
            return false;
        if(p->erase_required){
            if(work->vfl_target[ce]||p->source_row/128u==block||p->destination_row%128u)return false;
            work->vfl_target[ce]=(uint16_t)block;
        }else if(work->vfl_target[ce]!=block||p->source_row+8u!=p->destination_row)return false;
    }
    /* Keep the original control commit and every referenced record readable
     * until the new controller has committed. */
    for(unsigned n=0;n<LN_N58_DRAIN_LEGACY_RECORDS;n++){
        uint32_t old_vp=n+1u==LN_N58_DRAIN_LEGACY_RECORDS?ln_read_le32(base->wire+56):
            ln_read_le32(base->section[9]+4112u*n+4106u);
        uint16_t physical;
        unsigned ce=old_vp%4u;
        if(!ln_n58_wal_baseline_physical(base,ce,old_vp/512u,&physical)||
           physical==stage->target[ce].block)return false;
    }
    for(unsigned n=0;n<LN_N58_DRAIN_LEGACY_RECORDS;n++){
        const uint8_t *record=work->records+4112u*n;
        uint32_t page=ln_read_le32(record+4106u);
        unsigned ce=page%4u;
        if(page!=512u*layout->control_block+n||record[4110]!=255u||record[4111]!=255u||
           !ln_n58_media_page_encode(record,record+4096u,drain->state.parity[ce],work->encoded+n*bytes,bytes))
            return false;
        stage->page[n]=(struct ln_n58_drain_stage_page){ce,stage->target[ce].block*128u+n/4u};
    }
    for(unsigned n=0;n<32;n++)stage->plan_sha256[n]=reference->sha256[n];
    struct ln_sha256 hash;
    ln_sha256_init(&hash);
    ln_sha256_update(&hash,work->encoded,stage->pages*bytes);
    ln_sha256_finish(&hash,stage->encoded_sha256);
    return true;
}
