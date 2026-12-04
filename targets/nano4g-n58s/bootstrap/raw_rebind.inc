/* Included only by the existing exclusive native raw-source owner. */
static bool rebind_fail(struct ln_n58_native_rebind *r,unsigned why){
    r->error=why;r->active=r->complete=false;r->phase=7u;owner.write_failed=true;return false;
}
static bool rebind_current(const struct ln_n58_native_rebind *r){
    /* Full namespace/capture admission occurs at begin and semantic barriers.
     * The sole owner then holds these exact inputs while bounded page reads
     * and SHA-fenced publishers run; no full BASE rehash is added per page. */
    const struct ln_n58_wal_mount *m=r->mount;
    return rebind_owner==r&&r->started&&owner.active&&!owner.unsafe&&!owner.writer&&!owner.write_failed&&
        !activation.active&&!native_gc.active&&owner.source==m->source&&owner.epoch==r->epoch&&
        owner.write_epoch==r->epoch&&m->epoch==r->epoch&&!m->active&&m->complete&&m->ready&&
        !m->error&&!m->unsafe_latched&&!m->source->active&&!m->source->unsafe_latched&&
        m->source->epoch==r->epoch&&m->source->read==read&&
        m->source->context==(void *)(uintptr_t)r->epoch&&ln_n58_nand_dma_idle()&&
        equal(m->root_sha256,r->source_sha256,32u)&&equal(m->root->latest_digest,r->source_sha256,32u)&&
        equal(m->work->data.base_sha256,r->base_sha256,32u)&&
        equal(m->work->leases.selected.sha256,r->lease_sha256,32u);
}
static bool rebind_scan_begin(struct ln_n58_native_rebind *r,unsigned phase){
    struct ln_n58_context_policy policy;
    unsigned offset=phase==1u?0u:phase==3u?1u:2u;
    r->phase=phase;r->next=r->sequence=0;r->scan_epoch=r->epoch+offset;
    if(!ln_n58_context_policy_from_root(&r->desired,&policy)||
       !ln_n58_recovery_region_begin(&r->region,&r->desired,r->scan_epoch,r->projection)||
       !ln_n58_recovery_scan_begin(&r->old_maps,&policy.recovery,&r->mount->root->latest.map,
            r->region.scan.capacity,r->scan_epoch,r->old_table,sizeof(r->old_table))||
       !ln_n58_recovery_scan_begin(&r->new_maps,&policy.recovery,&r->capture->reference,
            r->region.scan.capacity,r->scan_epoch,r->new_table,sizeof(r->new_table))||
       !ln_n58_context_scan_begin(&r->context,&policy,r->desired.state.context_sha256,
            r->region.scan.capacity,r->scan_epoch,r->init,4096u))return rebind_fail(r,1u);
    return true;
}
bool ln_n58_volume_raw_rebind_begin(const struct ln_n58_relocate_map *capture,struct ln_n58_native_rebind *r){
    if(!span(capture,sizeof(*capture))||!span(r,sizeof(*r))||((uintptr_t)r&31u)||r->started||
       !ln_n58_relocate_map_valid(capture)||rebind_owner||!owner.active||owner.unsafe||owner.writer||
       owner.write_failed||activation.active||native_gc.active||owner.epoch>=UINT32_MAX-2u||
       owner.write_epoch>=owner.epoch||!owner.pins.complete||!ln_n58_nand_dma_idle())return false;
    struct ln_n58_wal_mount *m=capture->mount;
    const void *in[]={capture,capture->io,capture->files,capture->files->adapter,m,m->source,m->root,m->work,m->init,m->map,&owner,&activation,&native_gc};
    const unsigned sizes[]={sizeof(*capture),sizeof(*capture->io),sizeof(*capture->files),sizeof(*capture->files->adapter),
        sizeof(*m),sizeof(*m->source),sizeof(*m->root),sizeof(*m->work),4096u,m->map_bytes,sizeof(owner),sizeof(activation),sizeof(native_gc)};
    for(unsigned n=0;n<sizeof(in)/sizeof(in[0]);n++)if(!separate(r,sizeof(*r),in[n],sizes[n]))return false;
    if(owner.source!=m->source||owner.epoch!=m->epoch||m->source->read!=read||
       m->source->context!=(void *)(uintptr_t)owner.epoch||m->source->active||m->source->unsafe_latched||
       m->root->latest.state.physical_blocks!=owner.blocks||m->root->latest.state.physical_bytes!=owner.bytes||
       !equal((const uint8_t *)&owner.pins,(const uint8_t *)&m->work->pins,sizeof(owner.pins))||
       m->root->latest.state.generation>=UINT64_MAX-1u||
       equal(capture->reference.sha256,m->root->latest.map.sha256,32u))return false;
    *r=(struct ln_n58_native_rebind){.capture=capture,.mount=m,.desired=m->root->latest,
        .epoch=owner.epoch,.started=true,.active=true};
    __builtin_memcpy(r->source_sha256,m->root_sha256,32u);
    __builtin_memcpy(r->base_sha256,m->work->data.base_sha256,32u);
    __builtin_memcpy(r->lease_sha256,m->work->leases.selected.sha256,32u);
    struct ln_sha256 h;static const uint8_t domain[]={'L','N','N','4','R','B','N','1'};
    ln_sha256_init(&h);ln_sha256_update(&h,domain,sizeof(domain));ln_sha256_update(&h,r->source_sha256,32u);
    ln_sha256_update(&h,capture->reference.sha256,32u);ln_sha256_update(&h,r->lease_sha256,32u);
    ln_sha256_update(&h,(const uint8_t *)&r->epoch,sizeof(r->epoch));ln_sha256_finish(&h,r->claim);
    r->desired.map=capture->reference;r->desired.state.generation++;
    for(unsigned n=0;n<32u;n++){
        r->desired.state.previous_sha256[n]=r->source_sha256[n];
        r->desired.state.operation_id[n]=r->desired.state.semantic_id[n]=r->claim[n];
    }
    if(!ln_n58_recovery_root_encode(&r->desired,r->desired_wire,r->projection))return rebind_fail(r,2u);
    hash(r->desired_wire,4096u,r->desired_sha256);
    rebind_owner=r;owner.write_epoch=owner.epoch;
    return rebind_scan_begin(r,1u);
}
static bool rebind_read(struct ln_n58_native_rebind *r,unsigned ce,unsigned row){
    struct ln_n58_recovery_source *s=owner.source;uint8_t *buffers[]={r->raw,r->verify};
    for(unsigned pass=0;pass<2u;pass++){
        s->active=true;enum ln_n58_recovery_read_result result=s->read(s->context,ce,row,buffers[pass],owner.bytes);
        bool active=s->active;s->active=false;
        if(result!=LN_N58_RECOVERY_READ_IDLE||!active||s->unsafe_latched||!ln_n58_nand_dma_idle()){
            if(result!=LN_N58_RECOVERY_READ_FAILED||s->unsafe_latched||!ln_n58_nand_dma_idle())(void)uncertain();
            return rebind_fail(r,3u);
        }
    }
    return equal(r->raw,r->verify,owner.bytes)||rebind_fail(r,4u);
}
static bool rebind_inventory(struct ln_n58_native_rebind *r){
    if(r->next<512u){
        unsigned role=r->next/128u,row=r->next%128u;
        unsigned ce=role?r->desired.state.anchor_bank[role-1u]:r->desired.state.primary_bank;
        if(!rebind_read(r,ce,row))return false;
        unsigned first=(r->desired.state.apple_bytes+1535u)/1536u;
        if(role&&row>=first){
            bool erased=true;for(unsigned n=0;n<owner.bytes;n++)if(r->raw[n]!=255u){erased=false;break;}
            int corrected=erased?-1:ln_n58_boot_page_decode(r->raw,owner.bytes,true,r->frame);
            enum ln_n58_recovery_page status=erased?LN_N58_RECOVERY_RAW_FF:corrected<0?LN_N58_RECOVERY_OTHER:
                corrected?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
            if(!ln_n58_recovery_scan_page(&r->old_maps,r->scan_epoch,role-1u,row-first,status,r->frame,r->fragment)||
               !ln_n58_recovery_scan_page(&r->new_maps,r->scan_epoch,role-1u,row-first,status,r->frame,r->fragment)||
               !ln_n58_context_scan_page(&r->context,r->scan_epoch,role-1u,row-first,status,r->frame,r->fragment))return rebind_fail(r,5u);
            __builtin_memcpy(r->raw,r->verify,owner.bytes);
        }
        if(!ln_n58_recovery_region_page(&r->region,r->scan_epoch,role,row,LN_N58_REGION_READ,r->raw,r->frame,r->projection))return rebind_fail(r,6u);
        r->next++;return true;
    }
    if(!ln_n58_recovery_region_finish(&r->region,r->scan_epoch)||r->region.prefix_good!=15u||
       r->region.prefix_bad||r->region.primary_tail_bad||r->region.unreadable||
       r->region.scan.latest_mask!=7u||r->region.scan.latest_pristine_mask!=7u||
       !ln_n58_recovery_scan_finish(&r->old_maps,r->scan_epoch)||
       !ln_n58_context_scan_finish(&r->context,r->scan_epoch))return rebind_fail(r,7u);
    for(unsigned ce=0;ce<4u;ce++)if(r->region.prefix_corrected[ce])return rebind_fail(r,7u);
    bool new_complete=ln_n58_recovery_scan_finish(&r->new_maps,r->scan_epoch);
    const uint8_t *expected=r->phase==5u?r->desired_sha256:r->source_sha256;
    if(!equal(r->region.scan.latest_digest,expected,32u)||
       !ln_n58_context_scan_matches(&r->context,&r->region.scan,&r->desired,7u))return rebind_fail(r,8u);
    if(r->phase==5u){
        if(!new_complete||!ln_n58_recovery_scan_matches(&r->new_maps,&r->region.scan,&r->desired,7u))return rebind_fail(r,9u);
        r->active=false;r->complete=true;r->phase=6u;return true;
    }
    if(!ln_n58_relocate_map_valid(r->capture))return rebind_fail(r,10u);
    if(r->phase==1u){
        if(!ln_n58_recovery_map_publish_active_begin(&r->map_publisher,&r->region.scan,&r->old_maps,&r->new_maps,
            r->capture,r->claim,1u,&r->map_work))return rebind_fail(r,11u);
        r->phase=2u;r->sequence=0;return true;
    }
    if(!new_complete||!ln_n58_recovery_root_rebind_begin(&r->root_publisher,&r->region.scan,r->desired_wire,r->claim,1u,
        &r->old_maps,&r->new_maps,&r->context,r->capture,&r->root_work))return rebind_fail(r,12u);
    r->phase=4u;r->sequence=0;return true;
}
static bool rebind_publish(struct ln_n58_native_rebind *r){
    bool root=r->phase==4u;struct ln_n58_root_action a;
    if(!(root?ln_n58_recovery_root_publish_action(&r->root_publisher,&a):
        ln_n58_recovery_map_publish_action(&r->map_publisher,&a)))return rebind_fail(r,13u);
    if(a.kind==LN_N58_ROOT_ACTION_DONE)return rebind_scan_begin(r,root?5u:3u);
    if(a.sequence<=r->sequence||a.physical_bytes!=owner.bytes)return rebind_fail(r,14u);
    r->sequence=a.sequence;
    struct ln_n58_root_event e={.sequence=a.sequence,.member=a.member,.ordinal=a.ordinal,.physical_bytes=a.physical_bytes};
    __builtin_memcpy(e.claim,a.claim,32u);
    if(a.kind==LN_N58_ROOT_ACTION_IDLE)e.status=LN_N58_ROOT_OBS_IDLE;
    else{
        if(a.member>=3u||a.ordinal>=r->region.scan.capacity)return rebind_fail(r,14u);
        unsigned ce=r->desired.state.anchor_bank[a.member];
        unsigned first=(r->desired.state.apple_bytes+1535u)/1536u,row=first+a.ordinal;
        if(ce<1u||ce>3u||row<first||row>=128u||
           ln_n58_recovery_pins_protected(&owner.pins,ce,row)||
           ln_n58_recovery_pins_protected(&r->capture->pins,ce,row))return rebind_fail(r,15u);
        if(a.kind==LN_N58_ROOT_ACTION_PROGRAM){
            const uint8_t *raw=root?r->root_work.raw:r->map_work.raw;uint8_t digest[32];hash(raw,owner.bytes,digest);
            if(!equal(digest,a.physical_sha256,32u))return rebind_fail(r,16u);
            if(write_result(ln_n58_volume_raw_boot_program(&owner,ce,row,owner.bytes,raw))!=LN_N58_RECOVERY_READ_IDLE)return rebind_fail(r,17u);
            e.status=LN_N58_ROOT_OBS_PROGRAM;
        }else if(a.kind==LN_N58_ROOT_ACTION_EMPTY||a.kind==LN_N58_ROOT_ACTION_COPY||a.kind==LN_N58_ROOT_ACTION_VERIFY){
            if(!rebind_read(r,ce,row))return false;hash(r->raw,owner.bytes,e.physical_sha256);
            e.status=a.kind==LN_N58_ROOT_ACTION_EMPTY?LN_N58_ROOT_OBS_RAW_FF:LN_N58_ROOT_OBS_READ;
        }else return rebind_fail(r,18u);
    }
    return (root?ln_n58_recovery_root_publish_observe(&r->root_publisher,&e):
        ln_n58_recovery_map_publish_observe(&r->map_publisher,&e))||rebind_fail(r,19u);
}
bool ln_n58_volume_raw_rebind_poll(struct ln_n58_native_rebind *r){
    if(!span(r,sizeof(*r))||rebind_owner!=r||!r->active||r->complete)return false;
    if(!rebind_current(r)){
        if(!ln_n58_nand_dma_idle()||owner.unsafe||!owner.source||owner.source->active||owner.source->unsafe_latched)(void)uncertain();
        return rebind_fail(r,20u);
    }
    if(r->phase==1u||r->phase==3u||r->phase==5u)return rebind_inventory(r);
    if(r->phase==2u||r->phase==4u)return rebind_publish(r);
    return rebind_fail(r,20u);
}
bool ln_n58_volume_raw_rebind_complete(const struct ln_n58_native_rebind *r){
    return span(r,sizeof(*r))&&rebind_owner==r&&r->complete&&!r->active&&!r->error&&r->phase==6u&&rebind_current(r);
}
