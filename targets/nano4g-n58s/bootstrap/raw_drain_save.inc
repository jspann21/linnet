/* This owner only appends in the authenticated boot tails. No erase occurs
 * during publication. A cold boot never treats orphan plan frames as a Root. */
static bool save_read(struct ln_n58_drain_save *s,unsigned ce,unsigned row){
    owner.source->active=true;
    enum ln_n58_recovery_read_result result=read(owner.source->context,ce,row,s->verify,owner.bytes);
    s->fault_read_result=result;
    if(owner.source->unsafe_latched)return false;
    owner.source->active=false;
    return result==LN_N58_RECOVERY_READ_IDLE;
}

bool ln_n58_volume_raw_drain_save_begin(struct ln_n58_recovery_source *source,struct ln_n58_wal_mount *mount,
    const struct ln_n58_recovery_root_scan *head,struct ln_n58_drain_save *s,
    const struct ln_n58_drain_controller_work *controller,const struct ln_n58_drain_reference *reference,
    const uint8_t *wire){
    if(!source||!head||!s||!controller||!reference||!wire||drain_save||drain_controller||
       !owner.active||owner.unsafe||owner.write_failed||owner.writer||activation.active||native_gc.active||
       owner.source!=source||source->active||source->unsafe_latched||source->epoch!=owner.epoch||
       owner.write_epoch>=owner.epoch||!ln_n58_nand_dma_idle()||head->epoch!=owner.epoch||
       head->unreadable_mask||head->unsafe_latched||head->error||!head->complete||
       !span(s,sizeof(*s))||((uintptr_t)s&31u)||!separate(s,sizeof(*s),&owner,sizeof(owner))||
       !ln_n58_drain_reference_valid(reference)||
       !ln_n58_recovery_root_decode(s->root,&s->desired,s->projection)||
       !ln_n58_drain_plan_matches(&controller->view,&s->desired,controller->context)||
       !equal(controller->view.work->reference.sha256,reference->sha256,32)||
       !ln_n58_context_policy_from_root(&s->desired,&s->policy))return false;
    uint8_t digest[32];
    hash(wire,reference->bytes,digest);
    if(!equal(digest,reference->sha256,32))return false;
    hash(s->root,4096,digest);
    unsigned needed=reference->fragments+LN_N58_DRAIN_SAVE_OVERHEAD;
    if(mount){
        if(mount->root!=head||mount->source!=source||head->latest_mask!=7u||head->latest_pristine_mask!=7u||
           !ln_n58_wal_mount_active_root_repair(mount,source->epoch)||
           mount->work->data.committed||mount->work->heads.selected.generation||mount->work->baseline.logs||
           !equal(head->latest_digest,s->desired.state.previous_sha256,32))return false;
        s->section=0;
    }else{
        if(!equal(digest,head->latest_digest,32)||head->latest_pristine_mask==7u)return false;
        s->section=2;
    }
    for(unsigned n=0;n<3u;n++){
        bool missing=!(head->latest_pristine_mask&(1u<<n));
        if(head->high_water[n]>head->capacity||
           head->capacity-head->high_water[n]<(mount?needed:(missing?3u:2u)))return false;
        s->offset[n]=head->high_water[n];
    }
    s->epoch=owner.epoch;s->head=head;s->controller=controller;s->reference=reference;s->wire=wire;
    s->repair=!mount;s->member=s->part=0;
    owner.write_epoch=s->epoch;drain_save=s;
    s->fault_operation=0;s->fault_program_called=false;
    return true;
}

bool ln_n58_volume_raw_drain_save_poll(struct ln_n58_drain_save *s,bool *complete){
    if(s&&s==drain_save){
        s->fault_operation=1;s->fault_program_called=false;
        s->fault_ce=s->fault_row=s->fault_program_result=s->fault_read_result=
            s->fault_pass=s->fault_difference=UINT32_MAX;
    }
    if(!complete||!s||s!=drain_save||owner.unsafe||owner.write_failed||!owner.active||
       owner.source->active||owner.source->unsafe_latched||owner.epoch!=s->epoch||!ln_n58_nand_dma_idle())return false;
    *complete=false;
    unsigned member=s->member;
    unsigned parts=s->section==0u?s->reference->fragments:s->section==1u?3u:1u;
    bool skip=s->repair&&(s->head->latest_pristine_mask&(1u<<member));
    if(!skip){
        s->fault_operation=2;
        bool encoded=s->section==0u?
            ln_n58_drain_frame_encode(s->reference,s->wire,member,s->part,s->logical):
            s->section==1u?
                ln_n58_context_frame_encode(&s->policy,s->controller->context,member,s->part,s->logical):
                ln_n58_recovery_root_frame_encode(s->root,member,s->logical,s->projection);
        const struct ln_n58_journal_root *r=&s->head->latest.state;
        unsigned ce=r->anchor_bank[member],row=(r->apple_bytes+1535u)/1536u+s->offset[member]++;
        s->fault_ce=ce;s->fault_row=row;
        if(!encoded)return false;
        s->fault_operation=3;
        if(!ln_n58_boot_page_encode(s->logical,s->raw,owner.bytes))return false;
        s->fault_operation=4;
        if(!save_read(s,ce,row))return false;
        s->fault_operation=5;
        if(!drain_all_ff(s->verify,owner.bytes))return false;
        s->fault_operation=6;s->fault_program_called=true;
        s->fault_program_result=ln_n58_volume_raw_boot_program(&owner,ce,row,owner.bytes,s->raw);
        if(write_result(s->fault_program_result)!=LN_N58_RECOVERY_READ_IDLE)return false;
        for(unsigned pass=0;pass<2u;pass++){
            s->fault_pass=pass;s->fault_operation=7;
            if(!save_read(s,ce,row))return false;
            s->fault_operation=8;
            if(!equal(s->raw,s->verify,owner.bytes)){
                unsigned n=0;while(n<owner.bytes&&s->raw[n]==s->verify[n])n++;
                s->fault_difference=n;return false;
            }
        }
    }
    if(++s->part==parts){
        s->part=0;
        if(++s->member==3u){
            s->member=0;
            if(++s->section==3u){drain_save=0;*complete=true;}
        }
    }
    return true;
}
