/* Stock checkpoint programming owns the raw source until readback. */
enum {
    DRAIN_VFL_PROOF=1,DRAIN_VFL_INVENTORY,DRAIN_OLD_CONTROL,DRAIN_LOG_PROOF,DRAIN_LOG_TAIL,DRAIN_CURRENT_PROOF,
    DRAIN_LOG_ERASE,DRAIN_LOG_PROGRAM,DRAIN_TARGETS,DRAIN_FREE_POOL,DRAIN_FREE_VERIFY,
    DRAIN_VFL_ERASE,DRAIN_VFL_PROGRAM,DRAIN_PROGRAM
};

static bool drain_all_ff(const uint8_t *bytes,unsigned length){
    for(unsigned n=0;n<length;n++)if(bytes[n]!=255u)return false;
    return true;
}

static enum ln_n58_recovery_read_result drain_idle(void *context){
    if(!drain_controller||context!=owner.source->context||owner.source->epoch!=owner.epoch||
       !owner.source->active||owner.source->unsafe_latched||!ln_n58_nand_dma_idle())return uncertain();
    return owner.write_failed?LN_N58_RECOVERY_READ_FAILED:LN_N58_RECOVERY_READ_IDLE;
}

static enum ln_n58_recovery_read_result drain_program(void *context,unsigned ce,uint32_t row,
    const uint8_t *raw,unsigned bytes){
    enum ln_n58_recovery_read_result state=drain_idle(context);
    if(state!=LN_N58_RECOVERY_READ_IDLE)return state;
    const struct ln_n58_drain_controller_work *work=drain_controller;
    unsigned n=work->run.record;
    if(work->phase!=DRAIN_PROGRAM||work->run.phase!=LN_N58_DST_PROGRAM||n>=work->stage.pages||
       ce!=work->stage.page[n].ce||row!=work->stage.page[n].row||
       bytes!=owner.bytes||raw!=work->encoded+n*bytes)return LN_N58_RECOVERY_READ_FAILED;
    return write_result(ln_n58_volume_raw_program(&owner,ce,row,bytes,raw));
}

static enum ln_n58_recovery_read_result drain_erase(void *context,unsigned ce,unsigned block){
    enum ln_n58_recovery_read_result state=drain_idle(context);
    if(state!=LN_N58_RECOVERY_READ_IDLE)return state;
    const struct ln_n58_drain_controller_work *work=drain_controller;
    unsigned n=work->run.target;
    if(work->phase!=DRAIN_PROGRAM||work->run.phase!=LN_N58_DST_ERASE||n>=work->stage.targets||
       ce!=work->stage.target[n].ce||block!=work->stage.target[n].block)return LN_N58_RECOVERY_READ_FAILED;
    return write_result(ln_n58_volume_raw_erase(&owner,ce,block,owner.bytes));
}

bool ln_n58_volume_raw_drain_controller_begin(struct ln_n58_recovery_source *source,
    struct ln_n58_drain_controller_work *work){
    if(!source||drain_controller||!owner.active||owner.unsafe||owner.writer||owner.write_failed||
       activation.active||native_gc.active||source!=owner.source||source->active||source->unsafe_latched||
       source->epoch!=owner.epoch||source->read!=read||!ln_n58_nand_dma_idle()||
       !span(work,sizeof(*work))||((uintptr_t)work&31u)||!separate(work,sizeof(*work),&owner,sizeof(owner))||
       !separate(work,sizeof(*work),source,sizeof(*source))||work->stage.physical_bytes!=owner.bytes||
       work->stage.blocks!=owner.blocks)return false;

    work->run=(struct ln_n58_drain_stage){0};
    work->writer=(struct ln_n58_wal_writer){.source=source,.program=drain_program,.erase=drain_erase,
        .idle=drain_idle,.frozen=true};
    work->index=work->page=0;
    work->phase=DRAIN_VFL_PROOF;
    work->dirty=work->log_written=work->vfl_written=false;
    work->vfl_dirty=0;
    drain_controller=work;
    return true;
}

static bool drain_physical_read(struct ln_n58_drain_controller_work *work,unsigned ce,unsigned row){
    struct ln_n58_recovery_source *source=owner.source;
    source->active=true;
    enum ln_n58_recovery_read_result result=read(source->context,ce,row,work->stage_io.raw,owner.bytes);
    if(source->unsafe_latched)return false;
    source->active=false;
    return result==LN_N58_RECOVERY_READ_IDLE;
}

static bool drain_record_matches(struct ln_n58_drain_controller_work *work,unsigned ce,unsigned row,
    const uint8_t *payload,const uint8_t *metadata){
    uint8_t data[4096];
    unsigned parity=work->terminal.source.root.state.parity[ce];
    for(unsigned pass=0;pass<2;pass++){
        if(!drain_physical_read(work,ce,row)||
           ln_n58_media_page_decode(work->stage_io.raw,owner.bytes,parity,true,data)<0||
           !equal(data,payload,sizeof data)||!equal(work->stage_io.raw,metadata,10))return false;
    }
    return true;
}

static void drain_group_begin(struct ln_n58_drain_controller_work *work,unsigned phase){
    ln_sha256_init(&work->recovery_hash);
    ln_sha256_init(&work->current_hash);
    work->phase=phase;
    work->index=work->page=work->log_rank=0;
    work->log_valid=true;
}

static bool drain_old_checkpoint(struct ln_n58_drain_controller_work *work){
    const struct ln_n58_wal_baseline *base=&work->terminal.source.baseline;
    if(work->phase==DRAIN_VFL_PROOF){
        unsigned ce=work->index;
        const uint8_t *record=base->section[1]+4112u*ce;
        if(!drain_record_matches(work,ce,ln_read_le32(record+4106)+work->page,record,record+4096))return false;
        if(++work->page==8u){
            work->page=0;
            if(++work->index==4u){
                work->index=0;
                work->phase=work->terminal.sequence.count?DRAIN_VFL_INVENTORY:DRAIN_OLD_CONTROL;
            }
        }
        return true;
    }
    bool commit=work->index+1u==LN_N58_DRAIN_LEGACY_RECORDS;
    const uint8_t *record=commit?base->section[0]:base->section[9]+4112u*work->index;
    unsigned page=commit?ln_read_le32(base->wire+56):ln_read_le32(record+4106u);
    uint8_t metadata[10];
    const uint8_t *expected=record+4096u;
    if(commit){
        ln_write_le32(metadata,ln_read_le32(base->wire+52));
        ln_write_le32(metadata+4,UINT32_MAX);
        metadata[8]=255u;metadata[9]=0x43u;
        expected=metadata;
    }
    uint16_t physical;
    unsigned ce=page%4u;
    if(!ln_n58_wal_baseline_physical(base,ce,page/512u,&physical)||
       !drain_record_matches(work,ce,physical*128u+(page%512u)/4u,record,expected))return false;
    if(++work->index==LN_N58_DRAIN_LEGACY_RECORDS)drain_group_begin(work,DRAIN_LOG_PROOF);
    return true;
}

static bool drain_log_changed(const struct ln_n58_drain_controller_work *work){
    return (work->terminal.layout.difference[work->page>>3]>>(work->page&7u))&1u;
}

static bool drain_data_page(struct ln_n58_drain_controller_work *work,unsigned ce,uint32_t row,
    uint32_t lpn,uint32_t sequence,bool tail,bool log,uint8_t *data){
    unsigned parity=work->terminal.source.root.state.parity[ce];
    uint8_t *raw=work->stage_io.raw;
    if(!drain_physical_read(work,ce,row)||ln_n58_media_page_decode(raw,owner.bytes,parity,!log,data)<0)
        return false;
    unsigned tag=raw[9];
    uint32_t stored=ln_read_le32(raw+4);
    return raw[8]==255u&&ln_read_le32(raw)==lpn&&stored&&stored<=sequence&&
        (log?(stored==sequence&&tag==0x40u):
            (tail?(stored==sequence&&tag==0x41u):(tag==0x40u||tag==0x41u)));
}

static bool drain_current_page(struct ln_n58_drain_controller_work *work,uint32_t lpn){
    const struct ln_n58_drain_terminal2_work *t=&work->terminal;
    unsigned ce=work->page%4u;
    uint32_t sequence=ln_read_le32(t->source.baseline.section[3]+6u*t->layout.r_logical+2u);
    return drain_data_page(work,ce,work->current_group[ce]*128u+work->page/4u,
        lpn,sequence,work->page==511u,false,work->current_page);
}

static void drain_controller_targets(struct ln_n58_drain_controller_work *work){
    work->phase=DRAIN_TARGETS;
    work->index=work->page=0;
}

static bool drain_recovery_group(struct ln_n58_drain_controller_work *work){
    const struct ln_n58_drain_legacy_layout *layout=&work->terminal.layout;
    const bool from_current=work->phase==DRAIN_CURRENT_PROOF;
    unsigned ce=work->page%4u;
    uint32_t lpn=layout->r_logical*512u+work->page;
    bool changed=drain_log_changed(work);
    if(!drain_data_page(work,ce,work->old_group[ce]*128u+work->page/4u,lpn,layout->old_sequence,
           work->page==511u,false,work->old_page))return false;
    ln_sha256_update(&work->recovery_hash,work->old_page,4096);
    const uint8_t *payload=work->old_page;
    if(from_current){
        if(!drain_current_page(work,lpn)||equal(work->old_page,work->current_page,4096)==changed)return false;
        payload=work->current_page;
    }else if(changed){
        unsigned rank=work->log_rank++,bank=rank%4u;
        if(work->log_valid){
            work->log_valid=drain_data_page(work,bank,work->log_group[bank]*128u+rank/4u,
                lpn,layout->log_sequence,false,true,work->current_page)&&
                !equal(work->old_page,work->current_page,4096);
            if(owner.source->unsafe_latched||!ln_n58_nand_dma_idle())return false;
            if(work->log_valid)payload=work->current_page;
        }
    }
    ln_sha256_update(&work->current_hash,payload,4096);
    if(++work->page!=512u)return true;

    uint8_t digest[32];
    ln_sha256_finish(&work->recovery_hash,digest);
    if(!equal(digest,layout->old_sha256,32))return false;
    ln_sha256_finish(&work->current_hash,digest);
    bool current_matches=equal(digest,layout->current_sha256,32);
    if(from_current){
        if(!current_matches)return false;
        work->index=work->page=0;
        work->phase=DRAIN_LOG_ERASE;
    }else if(!work->log_pages){
        if(!current_matches)return false;
        drain_controller_targets(work);
    }else if(!work->log_valid||!current_matches){
        if(work->log_written)return false;
        drain_group_begin(work,DRAIN_CURRENT_PROOF);
    }else{
        work->page=work->log_pages;
        work->phase=DRAIN_LOG_TAIL;
    }
    return true;
}

static bool drain_log_tail(struct ln_n58_drain_controller_work *work){
    unsigned rank=work->page++,ce=rank%4u;
    if(!drain_physical_read(work,ce,work->log_group[ce]*128u+rank/4u))return false;
    if(!drain_all_ff(work->stage_io.raw,owner.bytes)){
        if(work->log_written)return false;
        drain_group_begin(work,DRAIN_CURRENT_PROOF);
    }else if(work->page==512u)drain_controller_targets(work);
    return true;
}

static bool drain_log_erase(struct ln_n58_drain_controller_work *work){
    unsigned ce=work->index;
    if(write_result(ln_n58_volume_raw_erase(&owner,ce,work->log_group[ce],owner.bytes))!=LN_N58_RECOVERY_READ_IDLE)
        return false;
    if(++work->index==4u){
        work->phase=DRAIN_LOG_PROGRAM;
        work->page=work->log_rank=0;
    }
    return true;
}

static bool drain_log_program(struct ln_n58_drain_controller_work *work){
    const struct ln_n58_drain_legacy_layout *layout=&work->terminal.layout;
    if(drain_log_changed(work)){
        uint32_t lpn=layout->r_logical*512u+work->page;
        unsigned rank=work->log_rank++,ce=rank%4u,row=work->log_group[ce]*128u+rank/4u;
        uint8_t meta[10];
        ln_write_le32(meta,lpn);ln_write_le32(meta+4,layout->log_sequence);
        meta[8]=255u;meta[9]=0x40u;
        unsigned parity=work->terminal.source.root.state.parity[ce];
        if(!drain_current_page(work,lpn)||!ln_n58_media_page_encode(work->current_page,meta,parity,work->log_raw,owner.bytes)||
           !drain_physical_read(work,ce,row)||!drain_all_ff(work->stage_io.raw,owner.bytes)||
           write_result(ln_n58_volume_raw_program(&owner,ce,row,owner.bytes,work->log_raw))!=LN_N58_RECOVERY_READ_IDLE||
           !drain_physical_read(work,ce,row)||!equal(work->stage_io.raw,work->log_raw,owner.bytes))return false;
    }
    if(++work->page==512u){
        work->log_written=true;
        drain_group_begin(work,DRAIN_LOG_PROOF);
    }
    return true;
}

static bool drain_target_inventory(struct ln_n58_drain_controller_work *work){
    const struct ln_n58_drain_stage_target *target=work->stage.target+work->index;
    unsigned row=target->block*128u+work->page;
    if(!drain_physical_read(work,target->ce,row))return false;
    uint8_t *raw=work->stage_io.raw;
    const unsigned commit=LN_N58_DRAIN_LEGACY_RECORDS-1u;
    if(raw[9]==0x43u&&(target->ce!=work->stage.page[commit].ce||row!=work->stage.page[commit].row||
       !equal(raw,work->encoded+commit*owner.bytes,owner.bytes))){
        uint8_t data[4096];
        /* Never erase another valid commit as new as the retained source. */
        if(ln_n58_media_page_decode(raw,owner.bytes,work->terminal.source.root.state.parity[target->ce],
                true,data)>=0&&ln_read_le32(raw)<=ln_read_le32(work->terminal.source.baseline.wire+52))return false;
    }
    if(++work->page==128u){
        work->page=0;
        if(++work->index==4u){work->index=0;work->phase=DRAIN_FREE_POOL;}
    }
    return true;
}

static bool drain_stock_program_begin(struct ln_n58_drain_controller_work *work,uint32_t now){
    work->phase=DRAIN_PROGRAM;
    return ln_n58_drain_stage_begin(&work->run,&work->stage,work->encoded,&work->writer,&work->stage_io,
        true,now,180000000u);
}

static const struct ln_n58_vfl_prepared *drain_vfl_expected(const struct ln_n58_drain_controller_work *work,
    unsigned ce,unsigned row){
    const struct ln_n58_vfl_retirement_sequence *sequence=&work->terminal.sequence;
    for(unsigned n=0;n<sequence->count;n++){
        const struct ln_n58_vfl_retirement_step *step=sequence->step+n;
        if(step->ce==ce&&row>=step->prepared.destination_row&&row-step->prepared.destination_row<8u)
            return &step->prepared;
    }
    return 0;
}

/* Scan every original ring before an erase. The old bank remains a complete
 * seed, including across a power cut during replay of the inactive ring. */
static bool drain_vfl_inventory(struct ln_n58_drain_controller_work *work,uint32_t now){
    const unsigned ce=work->index/4u,ring=work->index%4u;
    const struct ln_n58_vfl_sequence_source *base=work->terminal.sequence_source+ce;
    unsigned block=ln_read_le16(base->data+0x68e +ring*2u),row=block*128u+work->page;
    bool target=block==work->vfl_target[ce];
    const struct ln_n58_vfl_prepared *expected=drain_vfl_expected(work,ce,row);
    uint8_t *raw=work->stage_io.raw;
    unsigned parity=work->terminal.source.root.state.parity[ce];

    if(!block||block>=owner.blocks||!drain_physical_read(work,ce,row))return false;
    if(expected&&!ln_n58_media_page_encode(expected->data,expected->metadata,parity,work->log_raw,owner.bytes))
        return false;
    bool exact=expected&&equal(raw,work->log_raw,owner.bytes);
    if(!exact&&raw[8]==0u&&raw[9]==0x80u&&
       ln_n58_media_page_decode(raw,owner.bytes,parity,true,work->old_page)>=0){
        uint32_t counter=ln_read_le32(raw);
        /* Stock chooses the lowest local counter. Keep foreign winners and
         * equal counters intact when the plan does not account for them. */
        if(counter<=ln_read_le32(base->metadata)&&
           !(row>=base->row&&row-base->row<8u&&equal(work->old_page,base->data,4096)&&
             equal(raw,base->metadata,10))&&
           !(expected&&equal(work->old_page,expected->data,4096)&&equal(raw,expected->metadata,10)))return false;
    }
    if(target&&!(expected?exact:drain_all_ff(raw,owner.bytes)))work->vfl_dirty|=1u<<ce;
    if(++work->page!=128u)return true;
    work->page=0;
    if(++work->index!=16u)return true;
    work->index=0;
    if(!work->vfl_written){work->phase=DRAIN_OLD_CONTROL;return true;}
    if(work->vfl_dirty)return false;
    return drain_stock_program_begin(work,now);
}

static bool drain_vfl_erase(struct ln_n58_drain_controller_work *work){
    unsigned ce=work->index;
    if(work->vfl_dirty&(1u<<ce)){
        unsigned block=work->vfl_target[ce];
        if(!block)return false;
        if(!work->page&&write_result(ln_n58_volume_raw_erase(&owner,ce,block,owner.bytes))!=LN_N58_RECOVERY_READ_IDLE)
            return false;
        if(!drain_physical_read(work,ce,block*128u+work->page)||
           !drain_all_ff(work->stage_io.raw,owner.bytes))return false;
        if(++work->page!=128u)return true;
    }
    work->page=0;
    if(++work->index==4u){work->index=0;work->phase=DRAIN_VFL_PROGRAM;}
    return true;
}

static bool drain_vfl_program(struct ln_n58_drain_controller_work *work){
    const struct ln_n58_vfl_retirement_step *step=work->terminal.sequence.step+work->index;
    const struct ln_n58_vfl_prepared *p=&step->prepared;
    unsigned ce=step->ce,row=p->destination_row+work->page;
    if(work->vfl_dirty&(1u<<ce)){
        unsigned parity=work->terminal.source.root.state.parity[ce];
        if(!ln_n58_media_page_encode(p->data,p->metadata,parity,work->log_raw,owner.bytes)||
           !drain_physical_read(work,ce,row)||!drain_all_ff(work->stage_io.raw,owner.bytes)||
           write_result(ln_n58_volume_raw_program(&owner,ce,row,owner.bytes,work->log_raw))!=LN_N58_RECOVERY_READ_IDLE)
            return false;
        for(unsigned pass=0;pass<2u;pass++)
            if(!drain_physical_read(work,ce,row)||!equal(work->stage_io.raw,work->log_raw,owner.bytes))return false;
        if(++work->page!=8u)return true;
    }
    work->page=0;
    if(++work->index==work->terminal.sequence.count){
        work->index=work->vfl_dirty=0;
        work->vfl_written=true;
        work->phase=DRAIN_VFL_INVENTORY;
    }
    return true;
}

static bool drain_free_pool(struct ln_n58_drain_controller_work *work,uint32_t now){
    unsigned units=ln_read_le32(work->context+60);
    if(work->index>=units)return false;
    const struct ln_n58_context_unit *unit=work->terminal.terminal_units+work->index;
    unsigned ce=unit->ce,physical=unit->block;
    if(unit->role==LN_N58_CONTEXT_RETIRED)goto next_unit;
    if(unit->role!=LN_N58_CONTEXT_DATA||ce>=4u||!physical||physical==work->stage.target[ce].block||
       physical==work->old_group[ce]||(work->log_pages&&physical==work->log_group[ce])||
       ln_n58_recovery_pins_protected(&work->terminal.source.pins,ce,physical*128u))return false;
    if(work->page<128u){
        if(!drain_physical_read(work,ce,physical*128u+work->page))return false;
        bool blank=drain_all_ff(work->stage_io.raw,owner.bytes);
        if(work->phase==DRAIN_FREE_VERIFY&&!blank)return false;
        work->dirty|=!blank;
        work->page++;
        return true;
    }
    if(work->phase==DRAIN_FREE_POOL&&work->dirty){
        if(write_result(ln_n58_volume_raw_erase(&owner,ce,physical,owner.bytes))!=LN_N58_RECOVERY_READ_IDLE)
            return false;
        work->page=0;
        work->phase=DRAIN_FREE_VERIFY;
        return true;
    }
next_unit:
    work->page=0;work->dirty=false;
    work->phase=DRAIN_FREE_POOL;
    if(++work->index<units)return true;
    if(!work->vfl_dirty)return drain_stock_program_begin(work,now);
    work->index=0;
    work->phase=DRAIN_VFL_ERASE;
    return true;
}

bool ln_n58_volume_raw_drain_controller_poll(struct ln_n58_drain_controller_work *work,
    uint32_t now,bool *finished){
    if(!finished||!work||work!=drain_controller||!owner.active||owner.unsafe||
       owner.write_failed||owner.source->unsafe_latched||owner.source->epoch!=owner.epoch||
       !ln_n58_nand_dma_idle())return false;
    *finished=false;
    switch(work->phase){
    case DRAIN_VFL_PROOF:case DRAIN_OLD_CONTROL:return drain_old_checkpoint(work);
    case DRAIN_VFL_INVENTORY:return drain_vfl_inventory(work,now);
    case DRAIN_VFL_ERASE:return drain_vfl_erase(work);
    case DRAIN_VFL_PROGRAM:return drain_vfl_program(work);
    case DRAIN_LOG_PROOF:case DRAIN_CURRENT_PROOF:return drain_recovery_group(work);
    case DRAIN_LOG_TAIL:return drain_log_tail(work);
    case DRAIN_LOG_ERASE:return drain_log_erase(work);
    case DRAIN_LOG_PROGRAM:return drain_log_program(work);
    case DRAIN_TARGETS:return drain_target_inventory(work);
    case DRAIN_FREE_POOL:case DRAIN_FREE_VERIFY:return drain_free_pool(work,now);
    case DRAIN_PROGRAM:
        if(!ln_n58_drain_stage_poll(&work->run,now)||work->run.error)return false;
        if(work->run.complete){drain_controller=0;*finished=true;}
        return true;
    default:return false;
    }
}
