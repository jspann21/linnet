/* Private to the native OS storage owner. These witnesses live only across
 * adjacent epochs of one positive maintenance request. A cold mount starts
 * with neither witness. The fresh Root, BASE and HEAD checks always run. */
static struct {
    uint32_t epoch,units,blank[3];
    uint8_t policy[32],request[32];
} blank_checkpoint;
static uint8_t blank_checkpoint_sha[32];
static bool foreground_data_current(void);
static uint32_t group_recheck_check(uint32_t epoch){
    uint32_t proof[]={group_write.logical,epoch,ln_read_le32(os_media_job.request_sha256),
        group_write.weak[0],group_write.weak[1],group_write.weak[2],group_write.recheck_slot};
    return ln_crc32((const uint8_t *)proof,sizeof(proof));
}

static bool group_normalizing(void){
    return group_write.phase==GROUP_ADOPT&&group_write.normalize_epoch==source_epoch&&
        work.native.root_admission_epoch==work.region.scan.epoch&&os_media_job.goal==1u;
}
static bool promoted_census_phase(void){
    return phase==R_MEDIA_GROUP_CENSUS&&group_write.phase==GROUP_ADOPT;
}
static bool promoted_root(void){
    return group_write.phase==GROUP_ADOPT&&(phase==R_MEDIA_MERGE_PUBLISH||promoted_census_phase())&&
        work.native.root_admission_epoch==work.region.scan.epoch;
}
static bool recheck_owner(bool group){
    const struct ln_n58_wal_mount *m=&work.native;
    uint32_t admitted=m->root_admission_epoch?m->root_admission_epoch:source_epoch;
    if(!os_media_job.active||!refill_request_at(phase==R_MEDIA_READY&&
       ln_read_le32(os_media_job.request+128)==source_epoch,admitted)||
       source_epoch>=UINT32_MAX-2u||m->epoch!=source_epoch||m->work!=&NATIVE_WORK||
       m->root!=&work.region.scan||m->source!=&work.source||m->init!=work.init||
       m->map!=work.map||m->active||!m->complete||!m->ready||m->error||m->unsafe_latched||
       !equal(m->root_sha256,m->root->latest_digest,32)||!ln_n58_wal_policy_valid(&NATIVE_WORK.policy))return false;
    if(m->root_admission_epoch&&os_media_job.foreground_epoch!=source_epoch&&
       !promoted_root()&&!group_normalizing()&&(!group||!ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)))return false;
    return true;
}

static bool completed_refill_merge(void){
    const struct ln_n58_wal_publish *p=&work.first.publication;
    return (phase==R_MEDIA_MERGE_PUBLISH||promoted_census_phase())&&p->baseline_merged&&(!work.native.root_admission_epoch||promoted_root())&&
        p->epoch==source_epoch&&p->writer==&work.first.io&&p->data==&NATIVE_WORK.data&&
        p->work==&work.first.publish_work&&p->snapshot==publication_snapshot&&
        p->parts&&p->verified_base[0]==p->parts&&p->verified_base[1]==p->parts&&p->verified_base[2]==p->parts&&
        !p->mutation_started&&!p->reclamation_started&&!p->data_reclamation_started&&
        ln_n58_wal_publish_lease_current(p)&&merged_base_handoff(p);
}
static bool capture_blank_metadata(void){
    bool merged=phase==R_MEDIA_MERGE_PUBLISH||promoted_census_phase();
    if(!recheck_owner(phase==R_MEDIA_READY&&group_write.phase==GROUP_QUEUED)||(merged?!completed_refill_merge():
       (phase!=R_MEDIA_READY&&phase!=R_MEDIA_EVACUATE&&phase!=R_MEDIA_DATA_RECLAIM&&!(phase==R_MEDIA_RECLAIM&&group_normalizing()))))return false;
    uint32_t changed[3];
    if(!ln_n58_volume_raw_recheck_units(&work.native,merged?&work.first.media_merge:0,false,blank_checkpoint.blank,changed)||
       !(blank_checkpoint.blank[0]|blank_checkpoint.blank[1]|blank_checkpoint.blank[2]))return false;
    blank_checkpoint.epoch=source_epoch;
    blank_checkpoint.units=NATIVE_WORK.policy.units;
    base_retirement_digest(&NATIVE_WORK.policy,sizeof(NATIVE_WORK.policy),blank_checkpoint.policy);
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),blank_checkpoint.request);
    base_retirement_digest(&blank_checkpoint,sizeof(blank_checkpoint),blank_checkpoint_sha);
    return true;
}

static bool blank_checkpoint_current(void){
    const struct ln_n58_wal_mount *m=&work.native;
    const struct ln_n58_wal_scan *s=&NATIVE_WORK.leases;
    if(blank_checkpoint_epoch!=source_epoch||blank_checkpoint.epoch>=UINT32_MAX-1u||
       blank_checkpoint.epoch+1u!=source_epoch||!refill_request_current(false)||
       m->epoch!=source_epoch||m->root_admission_epoch||m->root!=&work.region.scan||
       m->source!=&work.source||m->work!=&NATIVE_WORK||m->error||m->unsafe_latched||
       !equal(m->root_sha256,work.region.scan.latest_digest,32)||
       work.first.io.source||work.first.io.program||work.first.io.erase||work.first.io.idle||
       work.first.io.active||work.first.io.unsafe_latched||work.first.io.consumed_epoch!=blank_checkpoint.epoch||
       work.source.epoch!=source_epoch||work.source.active||work.source.unsafe_latched||!work.source.read||
       work.source.context!=(void *)(uintptr_t)source_epoch||
       !s->active||s->complete||s->error||s->unsafe_latched||s->epoch!=source_epoch||
       !s->policy.units||s->policy.units>LN_N58_WAL_UNITS||s->policy.units!=blank_checkpoint.units||
       !equal(&s->policy,&NATIVE_WORK.policy,sizeof(s->policy)))return false;
    uint8_t sha[32];
    base_retirement_digest(&blank_checkpoint,sizeof(blank_checkpoint),sha);
    if(!equal(sha,blank_checkpoint_sha,32))return false;
    base_retirement_digest(&s->policy,sizeof(s->policy),sha);
    if(!equal(sha,blank_checkpoint.policy,32))return false;
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),sha);
    return equal(sha,blank_checkpoint.request,32);
}

static bool refill_metadata_poll(void){
    struct ln_n58_wal_mount *m=&work.native;
    if(m->phase!=LN_N58_WAL_MOUNT_LEASES)return false;
    bool consumed=m->blank_verified_epoch||m->retained_blank[0]||m->retained_blank[1]||m->retained_blank[2];
    if(!blank_checkpoint_epoch){
        if(consumed){fail(10);return true;}
        return false;
    }
    struct ln_n58_wal_scan *s=&NATIVE_WORK.leases;
    /* Check once per unit and at completion. All pages in every modified
     * unit go through the ordinary physical reader, including orphan leases. */
    if(s->next%128u&&s->next<s->policy.units*128u)return false;
    if(!blank_checkpoint_current()){
        blank_checkpoint_epoch=0;
        if(consumed){fail(10);return true;}
        return false;
    }
    unsigned unit=s->next/128u;
    if(unit>=s->policy.units){
        blank_checkpoint_epoch=0;
        if(unit!=s->policy.units||!equal(m->retained_blank,blank_checkpoint.blank,sizeof(m->retained_blank))){
            fail(10);return true;
        }
        m->blank_verified_epoch=source_epoch;
        return false;
    }
    uint32_t bit=1u<<(unit%32u);
    if(!(blank_checkpoint.blank[unit/32u]&bit))return false;
    if(s->high_water[unit]||s->unit_identity[unit]||
       ((s->damaged[unit/32u]|s->unreadable[unit/32u]|m->retained_blank[unit/32u])&bit)){
        fail(10);return true;
    }
    /* RAW_FF changes only the sequential scan cursor. All 128 positions are
     * covered by the same captured blank unit and independent writer bitmap. */
    m->blank_verified_epoch=UINT32_MAX;
    m->retained_blank[unit/32u]|=bit;
    s->next+=128u;
    return true;
}

static bool capture_head_unit(struct refill_inventory *c,const struct ln_n58_wal_data *d,unsigned n){
    /* The warm writer clears an obsolete LPN with a zero sequence. A
     * fresh scan initializes both words to UINT32_MAX for a nonmember. */
    for(unsigned j=0;j<128u;j++){
        unsigned slot=n*128u+j;
        struct ln_n58_wal_data_entry entry=d->entry[slot];
        if(!(d->unit[n].committed[j/8u]&(1u<<(j%8u)))){
            if(entry.lpn!=UINT32_MAX||(entry.sequence&&entry.sequence!=UINT32_MAX))return false;
            entry.sequence=UINT32_MAX;
        }
        c->index[slot]=entry;
    }
    return true;
}

/* The latest ordinary HEAD can change membership even in an untouched unit.
 * Compare its complete body with the new cold HEAD. Re-read DATA in every
 * physical unit modified since the cold census and every previously weak unit. */
static bool capture_group_inventory(void){
    const struct ln_n58_wal_io *io=&work.first.media;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    struct refill_inventory *c=&work.first.retained_inventory;
    bool normalize=group_normalizing()&&(phase==R_MEDIA_RECLAIM||phase==R_MEDIA_DATA_RECLAIM);
    if((!normalize&&(phase!=R_MEDIA_READY||group_write.phase!=GROUP_QUEUED))||!recheck_owner(true)||
       io->slot>1u||io->mount!=&work.native||io->live!=p||io->work!=&work.first.media_work||
       !ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)||
       p->writer!=&work.first.io||p->data!=d||p->snapshot!=publication_snapshot||
       p->work!=&work.first.publish_work||p->pending_head||p->head_failed||
       p->head_generation>=128u||!p->parts||p->parts+p->head_generation>=128u||
       p->verified_base[0]!=p->parts||p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       !ln_n58_wal_publish_lease_current(p)||p->reclaim_corrected_members||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||d->slots!=128u*d->overlay.units||d->next!=d->slots||
       d->entry!=NATIVE_WORK.index||d->work!=&NATIVE_WORK.data_work||d->pins!=&NATIVE_WORK.pins||d->init!=work.init||
       d->unreadable[0]||d->unreadable[1]||d->unreadable[2]||!refill_corrected_units(d,c->weak))return false;
    if(io->have_head){
        const struct ln_n58_wal_mutate *t=&io->transaction[io->slot];
        if(!p->mutation_started||!p->head_generation||p->head_owner!=t||t->live!=p||
           t->work!=&io->work->transaction[io->slot]||t->epoch!=source_epoch||!t->complete||!t->adopted||
           t->active||t->error||t->unsafe_latched||t->verified!=7u||t->phase!=LN_N58_WAL_PUBLISH_DONE||
           t->generation!=p->head_generation||d->base!=&t->base||d->overlay.wire!=t->work->body||
           !equal(t->head_sha256,p->head_sha256,32))return false;
    }else if(p->mutation_started||p->head_generation||p->head_owner||d->base!=&group_write.baseline||
             d->base->work!=&p->work->baseline||d->overlay.wire!=d->base->overlay.wire)return false;
    if(d->base->wire!=p->snapshot||d->base->bytes!=p->lease.snapshot_bytes||d->base->bytes>sizeof(publication_snapshot)||
       !equal(d->base_sha256,p->lease.snapshot_sha256,32)||!ln_n58_wal_data_inventory_current(d))return false;
    uint32_t blank[3],changed[3];
    if(!ln_n58_volume_raw_recheck_units(&work.native,0,true,blank,changed))return false;
    const struct ln_n58_wal_reclaim *r=&work.first.media_data;
    bool reclaimed=normalize&&p->adopted_merge&&p->data_reclamation_started;
    if(reclaimed){
        if(r->live!=p||r->epoch!=source_epoch||!ln_n58_volume_raw_reclaim_matches(r)||
           !equal(changed,r->victims,sizeof(changed)))return false;
    }else if(!io->have_head&&(changed[0]|changed[1]|changed[2]))return false;
    for(unsigned i=0;i<3u;i++){c->weak[i]|=changed[i];c->erased[i]=reclaimed?changed[i]:0;}
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit *u=c->unit+n;
        if(!ln_n58_wal_state_unit(&d->overlay,n,u)||!equal(u,d->unit+n,sizeof(*u))||
           d->physical_high_water[n]>128u||!capture_head_unit(c,d,n))return false;
        c->physical[n]=(uint8_t)d->physical_high_water[n];
    }
    c->epoch=source_epoch;c->slots=d->slots;c->committed=d->committed;c->minimum=d->minimum;
    c->sequence=d->overlay.sequence;c->head_generation=p->head_generation;
    refill_copy(c->head,p->head_sha256,32);refill_copy(c->lease,p->lease_sha256,32);
    refill_copy(c->snapshot,p->lease.snapshot_sha256,32);refill_copy(c->mapping,d->base->mapping_sha256,32);
    base_retirement_digest(d->pins,sizeof(*d->pins),c->pins);
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),c->request);
    base_retirement_digest(c,sizeof(*c),work.first.retained_sha256);return true;
}

static bool capture_evacuated_data(void){
    const struct ln_n58_wal_evacuate *e=&work.first.media_evacuation;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    struct refill_inventory *c=&work.first.retained_inventory;
    if(!recheck_owner(false)||e->live!=p||e->work!=&work.first.media_evacuation_work||
       e->epoch!=source_epoch||e->phase!=LN_N58_WAL_PUBLISH_DONE||!e->complete||e->active||e->error||
       e->unsafe_latched||!e->head_phase||e->member!=3u||e->verified!=7u||e->corrected_bits||
       !e->pages||e->pages>=128u||e->copied!=e->pages||e->target==e->victim||
       p->data!=d||p->writer!=&work.first.io||p->snapshot!=publication_snapshot||p->epoch!=source_epoch||
       !p->complete||p->active||p->error||p->unsafe_latched||!p->mutation_started||p->baseline_merged||
       p->verified_leases!=7u||!p->parts||p->verified_base[0]!=p->parts||
       p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       d->epoch!=source_epoch||d->source!=&work.source||d->base!=&NATIVE_WORK.baseline||
       d->entry!=NATIVE_WORK.index||d->pins!=&NATIVE_WORK.pins||d->init!=work.init||
       d->work!=&NATIVE_WORK.data_work||!d->complete||d->active||d->error||d->unsafe_latched||
       !refill_corrected_units(d,c->weak)||d->unreadable[0]||d->unreadable[1]||d->unreadable[2]||
       !d->overlay.units||d->overlay.units>80u||d->slots!=128u*d->overlay.units||d->next!=d->slots||
       e->target>=d->overlay.units||e->victim>=d->overlay.units||d->physical_high_water[e->target]||
       e->base.wire!=p->snapshot||e->base.bytes!=p->lease.snapshot_bytes||
       !e->base.bytes||e->base.bytes>sizeof(publication_snapshot))return false;
    uint32_t blank[3],changed[3];
    if(!ln_n58_volume_raw_recheck_units(&work.native,0,false,blank,changed))return false;
    for(unsigned i=0;i<3u;i++)if(changed[i]!=(e->target/32u==i?1u<<(e->target%32u):0u))return false;
    if(work.native.root_admission_epoch){
        if(!foreground_data_current())return false;
    }else if(!ln_n58_wal_mount_active_root_repair(&work.native,source_epoch))return false;
    uint8_t sha[32];
    ln_n58_wal_data_inventory_digest(d,sha);
    if(!equal(sha,d->inventory_sha256,32))return false;
    base_retirement_digest(p->snapshot,p->lease.snapshot_bytes,sha);
    if(!equal(sha,p->lease.snapshot_sha256,32))return false;
    const struct ln_n58_wal_mutate_work *transaction=&e->work->transaction;
    base_retirement_digest(transaction->lease,4096,sha);
    if(!equal(sha,p->lease_sha256,32))return false;
    base_retirement_digest(transaction->head,4096,sha);
    if(!equal(sha,e->head_sha256,32))return false;
    struct ln_n58_wal_head head;
    struct ln_n58_wal_state_view overlay;
    if(!ln_n58_wal_head_decode(&p->policy,transaction->lease,transaction->head,&head)||
       head.generation!=1u||!equal(head.parent_sha256,p->lease.snapshot_sha256,32)||
       !ln_n58_wal_baseline_overlay(&e->base,d->pins,transaction->head+256u,head.body_bytes,&overlay)||
       overlay.units!=d->overlay.units||overlay.sequence!=d->overlay.sequence)return false;
    for(unsigned n=0;n<overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_state_unit(&overlay,n,&u)||u.ce!=d->unit[n].ce||
           u.block!=d->unit[n].block||u.virtual_block!=d->unit[n].virtual_block||
           d->physical_high_water[n]>128u)return false;
        for(unsigned i=0;i<16u;i++){
            unsigned bits=e->pages>8u*i?e->pages-8u*i:0u;
            uint8_t target_bits=bits>=8u?255u:(uint8_t)((1u<<bits)-1u);
            uint8_t expected=n==e->victim?0u:n==e->target?target_bits:d->unit[n].committed[i];
            if(u.committed[i]!=expected||(n==e->target&&d->unit[n].committed[i]))return false;
        }
        c->unit[n]=u;c->physical[n]=(uint8_t)(n==e->target?e->pages:d->physical_high_water[n]);
        if(!capture_head_unit(c,d,n))return false;
    }
    unsigned copied=0;
    for(unsigned page=0;page<128u;page++)if(d->unit[e->victim].committed[page/8u]&(1u<<(page%8u))){
        if(copied>=e->pages)return false;
        c->index[e->target*128u+copied++]=d->entry[e->victim*128u+page];
        c->index[e->victim*128u+page]=(struct ln_n58_wal_data_entry){UINT32_MAX,UINT32_MAX};
    }
    if(copied!=e->pages)return false;
    /* Re-read both ends of the move. The fresh, triply published HEAD
     * decides membership; retained entries must match that entire result. */
    for(unsigned i=0;i<3u;i++)c->erased[i]=changed[i];
    c->erased[e->victim/32u]|=1u<<(e->victim%32u);
    c->head_generation=1u;c->epoch=source_epoch;c->slots=d->slots;c->committed=d->committed;
    c->minimum=d->minimum;c->sequence=overlay.sequence;
    refill_copy(c->head,e->head_sha256,32);refill_copy(c->lease,p->lease_sha256,32);
    refill_copy(c->snapshot,p->lease.snapshot_sha256,32);refill_copy(c->mapping,e->base.mapping_sha256,32);
    base_retirement_digest(d->pins,sizeof(*d->pins),c->pins);
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),c->request);
    base_retirement_digest(c,sizeof(*c),work.first.retained_sha256);
    return true;
}

/* Reorder the old physical inventory by the new BASE tuples. Read every
 * newly released block, every source of this copy, and every corrected unit. */
static bool merged_data_index(struct refill_inventory *c,const struct ln_n58_wal_data *d,
    const struct ln_n58_wal_baseline *base,const struct ln_n58_wal_merge_copy *m,const uint32_t changed[3],
    const uint32_t weak[3]){
    uint32_t old_needed[3]={0},matched[3]={0};unsigned chips=0;
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit old;
        if(!ln_n58_wal_state_unit(&d->overlay,n,&old)||!equal(&old,d->unit+n,sizeof(old))||
           d->physical_high_water[n]>128u||old.ce>=4u)return false;
        uint32_t bit=1u<<(n%32u);
        bool touched=(changed[n/32u]&bit)!=0;
        if(touched!=(old.virtual_block==m->target))return false;
        if(touched){
            if((chips&(1u<<old.ce))||old.block!=m->destination[old.ce]||d->physical_high_water[n])return false;
            chips|=1u<<old.ce;
        }else old_needed[n/32u]|=bit;
    }
    if(chips!=15u)return false;
    for(unsigned n=0;n<3u;n++)c->weak[n]=c->erased[n]=0;
    c->committed=0;c->slots=base->overlay.units*128u;
    for(unsigned n=0;n<base->overlay.units;n++){
        struct ln_n58_wal_data_unit *u=c->unit+n;
        if(!ln_n58_wal_state_unit(&base->overlay,n,u))return false;
        unsigned old=0;
        while(old<d->overlay.units&&(d->unit[old].ce!=u->ce||d->unit[old].block!=u->block))old++;
        bool prior=old<d->overlay.units;
        if(prior){
            uint32_t bit=1u<<(old%32u);
            if(!(old_needed[old/32u]&bit)||(matched[old/32u]&bit)||d->unit[old].virtual_block!=u->virtual_block)return false;
            matched[old/32u]|=bit;
        }
        bool reread=!prior||(weak[old/32u]&(1u<<(old%32u)));
        c->physical[n]=prior?(uint8_t)d->physical_high_water[old]:UINT8_MAX;
        for(unsigned page=0;page<128u;page++){
            struct ln_n58_wal_data_entry entry={UINT32_MAX,UINT32_MAX};
            bool live=prior&&(d->unit[old].committed[page/8u]&(1u<<(page%8u)));
            if(live){
                entry=d->entry[old*128u+page];
                if(entry.lpn==UINT32_MAX||entry.sequence==UINT32_MAX||page>=c->physical[n])return false;
                /* Only the four destination banks were programmed. Removing
                 * a logical member from a pristine old unit preserves its
                 * physical high water and every surviving page. */
                if(entry.lpn/512u==m->logical)live=false;
            }
            if(live!=((u->committed[page/8u]&(1u<<(page%8u)))!=0))return false;
            if(live){
                if(ln_n58_wal_baseline_matches_sequence(base,entry.lpn,entry.sequence))return false;
                c->committed++;
            }else entry=(struct ln_n58_wal_data_entry){UINT32_MAX,UINT32_MAX};
            c->index[n*128u+page]=entry;
        }
        if(reread)c->weak[n/32u]|=1u<<(n%32u);
    }
    return equal(matched,old_needed,sizeof(matched));
}
static bool capture_merged_data(void){
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_merge_copy *m=&work.first.media_merge;
    const struct ln_n58_wal_data *d=&NATIVE_WORK.data;
    struct refill_inventory *c=&work.first.retained_inventory;
    uint32_t blank[3],changed[3],weak[3];uint8_t sha[32];
    if(!recheck_owner(false)||!completed_refill_merge()||!ln_n58_wal_mount_merge_source(&work.native,source_epoch)||
       !ln_n58_wal_data_inventory_current(d)||!refill_corrected_units(d,weak)||
       !ln_n58_volume_raw_recheck_units(&work.native,m,false,blank,changed))return false;
    if(group_write.phase==GROUP_ADOPT&&group_write.recheck_epoch){
        if(group_write.recheck_epoch+1u!=source_epoch||group_write.recheck_slot!=d->slots||
           group_write.recheck_check!=group_recheck_check(group_write.recheck_epoch))return false;
        for(unsigned n=0;n<3u;n++)weak[n]|=group_write.weak[n];
    }
    base_retirement_digest(p->snapshot,p->lease.snapshot_bytes,sha);
    if(!equal(sha,p->lease.snapshot_sha256,32))return false;
    struct ln_n58_wal_baseline base;
    if(!ln_n58_wal_baseline_decode(&p->policy,d->init,d->pins,p->snapshot,p->lease.snapshot_bytes,
       &m->work->proposal.baseline,&base)||base.sequence!=m->sequence||base.sequence!=d->overlay.sequence+1u||
       !base.overlay.units||base.overlay.units>LN_N58_WAL_UNITS||!merged_data_index(c,d,&base,m,changed,weak))return false;
    c->head_generation=0;c->epoch=source_epoch;c->minimum=d->minimum;c->sequence=base.overlay.sequence;
    refill_copy(c->snapshot,p->lease.snapshot_sha256,32);refill_copy(c->lease,p->lease_sha256,32);
    refill_copy(c->mapping,base.mapping_sha256,32);
    base_retirement_digest(d->pins,sizeof(*d->pins),c->pins);
    base_retirement_digest(os_media_job.request,sizeof(os_media_job.request),c->request);
    base_retirement_digest(c,sizeof(*c),work.first.retained_sha256);
    return true;
}
