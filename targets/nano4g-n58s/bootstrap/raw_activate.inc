/* Private native activation owner; included by volume_raw_source.c. All
 * control, frame, row and completion values originate inside this owner. */
#define ACT activation
static bool activate_fail(unsigned why){
    ACT.error=why;ACT.phase=5;ACT.active=false;owner.write_failed=true;return false;
}
static bool activate_current(struct ln_n58_wal_mount *m){
    if(!(m&&m==ACT.mount&&owner.active&&!owner.unsafe&&!owner.writer&&!owner.write_failed&&
        owner.epoch==ACT.epoch&&owner.source==m->source&&m->epoch==ACT.epoch&&
        owner.source&&!owner.source->active&&!owner.source->unsafe_latched&&ln_n58_nand_dma_idle()&&
        equal(m->root_sha256,ACT.source_sha256,32)&&
        (!ACT.offer||(ACT.update&&ACT.update->complete&&ACT.update->retired&&!ACT.update->active&&
            !ACT.update->pending&&!ACT.update->error&&equal(ACT.update->root_sha256,ACT.source_sha256,32)))&&
        (!ACT.attempt||(ACT.boot&&ACT.boot->complete&&ACT.boot->retired&&!ACT.boot->active&&
            !ACT.boot->pending&&!ACT.boot->error&&equal(ACT.boot->root_sha256,ACT.source_sha256,32)))))return false;
    /* BEGIN proved the complete immutable mount and disjoint workspaces.
     * While active, source reads accept only ACT.raw/verify and competing
     * bind/unbind/close/writer operations are refused. Seal the small owner
     * bindings on every read-only step; recheck full mount admission before
     * programming and before granting completion. Image admission retains
     * its separate OFFER/ATTEMPT checks and immutable retired descriptor. */
    uint8_t sha[32];hash(m,sizeof(*m),sha);
    if(!equal(sha,ACT.mount_binding_sha256,32))return false;
    hash(owner.source,sizeof(*owner.source),sha);
    if(!equal(sha,ACT.source_binding_sha256,32))return false;
    if(ACT.offer)hash(ACT.update,sizeof(*ACT.update),sha);
    else if(ACT.attempt)hash(ACT.boot,sizeof(*ACT.boot),sha);
    else return true;
    return equal(sha,ACT.image_binding_sha256,32);
}
static bool activate_full_current(struct ln_n58_wal_mount *m){
    return activate_current(m)&&
        (!(ACT.repair||ACT.offer||ACT.reset||ACT.attempt||ACT.healthy)?ln_n58_wal_mount_initial_activation(m,ACT.epoch):
            ln_n58_wal_mount_active_root_repair(m,ACT.epoch));
}
static bool activate_scan_begin(bool verify){
    struct ln_n58_context_policy context;
    ACT.next=ACT.sequence=0;ACT.scan_epoch=ACT.epoch+(verify?1u:0u);
    if(!ln_n58_context_policy_from_root(&ACT.desired,&context)||
       !ln_n58_recovery_region_begin(&ACT.region,&ACT.desired,ACT.scan_epoch,ACT.projection)||
       !ln_n58_recovery_scan_begin(&ACT.maps,&context.recovery,&ACT.desired.map,
            ACT.region.scan.capacity,ACT.scan_epoch,ACT.map,sizeof(ACT.map))||
       !ln_n58_context_scan_begin(&ACT.context,&context,ACT.desired.state.context_sha256,
            ACT.region.scan.capacity,ACT.scan_epoch,ACT.init,4096))return activate_fail(1);
    ACT.phase=verify?3u:1u;return true;
}
static bool root_change_begin(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *update,bool reset,
    struct ln_n58_wal_boot *boot,bool healthy){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!span(m->source,sizeof(*m->source))||
       !span(m->root,sizeof(*m->root))||!span(m->work,sizeof(*m->work))||
       !separate(m,sizeof(*m),&ACT,sizeof(ACT))||!separate(m->source,sizeof(*m->source),&ACT,sizeof(ACT))||
       !separate(m->root,sizeof(*m->root),&ACT,sizeof(ACT))||!separate(m->work,sizeof(*m->work),&ACT,sizeof(ACT))||
       !separate(m->init,4096,&ACT,sizeof(ACT))||!separate(m->map,m->map_bytes,&ACT,sizeof(ACT))||
       !owner.active||owner.unsafe||owner.writer||owner.write_failed||!owner.source||owner.source!=m->source||
       owner.source->read!=read||owner.source->context!=(void *)(uintptr_t)owner.epoch||
       owner.epoch!=m->epoch||owner.epoch>=UINT32_MAX-2u||ACT.active||native_gc.active||rebind_owner||ACT.epoch>=owner.epoch||
       m->source->active||m->source->unsafe_latched||!ln_n58_nand_dma_idle())return false;
    bool offer=update!=0,attempt=boot!=0;
    bool repair=!offer&&!reset&&!attempt&&!healthy&&m->root->latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE;
    if((offer&&(reset||attempt||healthy))||(reset&&(attempt||healthy))||(attempt&&healthy))return false;
    if(offer){
        if(!span(update,sizeof(*update))||!span(update->work,sizeof(*update->work))||
           !span(update->adapter,sizeof(*update->adapter))||
           !span(update->adapter->io,sizeof(*update->adapter->io))||
           !separate(update,sizeof(*update),&ACT,sizeof(ACT))||
           !separate(update->work,sizeof(*update->work),&ACT,sizeof(ACT))||
           !separate(update->image,update->bytes,&ACT,sizeof(ACT))||
           !separate(update,sizeof(*update),&owner,sizeof(owner))||
           !separate(update->work,sizeof(*update->work),&owner,sizeof(owner))||
           !separate(update->image,update->bytes,&owner,sizeof(owner))||
           !update->retired||!ln_n58_wal_update_prepared(update)||
           update->adapter->io->mount!=m||!equal(update->root_sha256,m->root_sha256,32)||
           m->root->latest_mask!=7u||m->root->latest_pristine_mask!=7u||
           !ln_n58_wal_mount_active_root_repair(m,m->epoch))return false;
    }else if(attempt){
        if(!span(boot,sizeof(*boot))||!span(boot->work,sizeof(*boot->work))||
           !span(boot->files,sizeof(*boot->files))||!span(boot->files->adapter,sizeof(*boot->files->adapter))||
           !span(boot->files->adapter->io,sizeof(*boot->files->adapter->io))||
           !separate(boot,sizeof(*boot),&ACT,sizeof(ACT))||
           !separate(boot->work,sizeof(*boot->work),&ACT,sizeof(ACT))||
           !separate(boot->image,boot->bytes,&ACT,sizeof(ACT))||
           !separate(boot,sizeof(*boot),&owner,sizeof(owner))||
           !separate(boot->work,sizeof(*boot->work),&owner,sizeof(owner))||
           !separate(boot->image,boot->bytes,&owner,sizeof(owner))||
           !boot->retired||!ln_n58_wal_boot_prepared(boot)||
           boot->files->adapter->io->mount!=m||!equal(boot->root_sha256,m->root_sha256,32)||
           m->root->latest_mask!=7u||m->root->latest_pristine_mask!=7u||
           !ln_n58_wal_mount_active_root_repair(m,m->epoch))return false;
    }else if(healthy){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        struct ln_n58_native_boot_handoff h;
        if(!ln_n58_native_boot_snapshot(&h)||h.slot>1u||
           !equal(h.root_sha256,m->root_sha256,32)||h.root_generation!=m->root->latest.state.generation||
           h.boot_generation!=m->root->latest.state.boot.generation||
           !m->root->latest.state.boot.attempt_pending||m->root->latest.state.boot.candidate_slot!=h.slot||
           h.image_bytes!=m->root->latest.state.slot_bytes[h.slot]||
           !equal(h.image_sha256,m->root->latest.state.slot_sha256[h.slot],32)||
           !equal(h.image_header+36,m->root->latest.state.slot_build[h.slot],32)||
           m->root->latest_mask!=7u||m->root->latest_pristine_mask!=7u||
           !ln_n58_wal_mount_active_root_repair(m,m->epoch))return false;
#else
        return false;
#endif
    }else if(reset){
        if(!m->root->latest.state.boot.attempt_pending||m->root->latest_mask!=7u||
           m->root->latest_pristine_mask!=7u||!ln_n58_wal_mount_active_root_repair(m,m->epoch))return false;
    }else if(repair){
        if((m->root->latest_mask==7u&&m->root->latest_pristine_mask==7u)||
           !ln_n58_wal_mount_active_root_repair(m,m->epoch))return false;
    }else if(!ln_n58_wal_mount_initial_activation(m,m->epoch))return false;
    ACT=(__typeof__(ACT)){0};ACT.mount=m;ACT.epoch=m->epoch;ACT.desired=m->root->latest;
    ACT.repair=repair;ACT.offer=offer;ACT.update=update;ACT.reset=reset;ACT.attempt=attempt;ACT.boot=boot;ACT.healthy=healthy;
    if(offer||attempt){
        if(!ln_n58_recovery_root_decode(offer?update->work->desired_root:boot->work->desired_root,
            &ACT.desired,ACT.projection))return activate_fail(2);
    }else if(!repair&&!reset&&!healthy){ACT.desired.native_ownership=LN_N58_RECOVERY_NATIVE_ACTIVE;ACT.desired.state.generation++;}
    const uint8_t activate_domain[8]={'L','N','N','4','A','C','T','1'};
    const uint8_t repair_domain[8]={'L','N','N','4','A','R','P','1'};struct ln_sha256 h;
    if(healthy){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        struct ln_n58_native_boot_handoff proof;
        static const uint8_t domain[8]={'L','N','N','4','H','L','T','1'};
        if(!ln_n58_native_boot_snapshot(&proof))return activate_fail(2);
        struct ln_n58_boot_change request={.kind=LN_N58_BOOT_HEALTHY,.slot=proof.slot,.readiness=LINNET_BOOT_HEALTH_ALL};
        ln_sha256_init(&h);ln_sha256_update(&h,domain,8);ln_sha256_update(&h,m->root_sha256,32);
        ln_sha256_update(&h,proof.image_sha256,32);ln_sha256_finish(&h,ACT.claim);
        for(unsigned n=0;n<32;n++){request.expected_root_sha256[n]=m->root_sha256[n];request.operation_id[n]=ACT.claim[n];}
        if(!ln_n58_recovery_root_encode(&m->root->latest,ACT.work.canonical,ACT.projection)||
           ln_n58_recovery_boot_prepare(ACT.work.canonical,&request,0,0,&ACT.boot_work,ACT.wire)!=LN_N58_BOOT_CHANGE_PREPARED||
           !ln_n58_recovery_root_decode(ACT.wire,&ACT.desired,ACT.projection))return activate_fail(2);
#else
        return activate_fail(2);
#endif
    }else if(reset){
        static const uint8_t reset_domain[8]={'L','N','N','4','R','S','T','1'};
        struct ln_n58_boot_change request={.kind=LN_N58_BOOT_RESET,.slot=LINNET_BOOT_NO_SLOT};
        ln_sha256_init(&h);ln_sha256_update(&h,reset_domain,8);ln_sha256_update(&h,m->root_sha256,32);
        ln_sha256_finish(&h,ACT.claim);
        for(unsigned n=0;n<32;n++){request.expected_root_sha256[n]=m->root_sha256[n];request.operation_id[n]=ACT.claim[n];}
        if(!ln_n58_recovery_root_encode(&m->root->latest,ACT.work.canonical,ACT.projection)||
           ln_n58_recovery_boot_prepare(ACT.work.canonical,&request,0,0,&ACT.boot_work,ACT.wire)!=LN_N58_BOOT_CHANGE_PREPARED||
           !ln_n58_recovery_root_decode(ACT.wire,&ACT.desired,ACT.projection))return activate_fail(2);
    }else if(offer||attempt){for(unsigned n=0;n<32;n++)ACT.claim[n]=ACT.desired.state.operation_id[n];}
    else{
        ln_sha256_init(&h);ln_sha256_update(&h,repair?repair_domain:activate_domain,8);ln_sha256_update(&h,m->root_sha256,32);
        ln_sha256_update(&h,m->work->leases.selected.sha256,32);ln_sha256_finish(&h,ACT.claim);
    }
    for(unsigned n=0;n<32;n++){
        ACT.source_sha256[n]=m->root_sha256[n];
        if(!repair&&!offer&&!reset&&!attempt&&!healthy){
            ACT.desired.state.previous_sha256[n]=m->root_sha256[n];
            ACT.desired.state.operation_id[n]=ACT.desired.state.semantic_id[n]=ACT.claim[n];
        }
    }
    if(!ln_n58_recovery_root_encode(&ACT.desired,ACT.wire,ACT.projection))return activate_fail(2);
    if(offer&&!equal(ACT.wire,update->work->desired_root,4096))return activate_fail(2);
    if(attempt&&!equal(ACT.wire,boot->work->desired_root,4096))return activate_fail(2);
    hash(ACT.wire,4096,ACT.digest);
    hash(m,sizeof(*m),ACT.mount_binding_sha256);
    hash(m->source,sizeof(*m->source),ACT.source_binding_sha256);
    if(offer)hash(update,sizeof(*update),ACT.image_binding_sha256);
    else if(attempt)hash(boot,sizeof(*boot),ACT.image_binding_sha256);
    ACT.active=true;return activate_scan_begin(false);
}
bool ln_n58_volume_raw_activate_begin(struct ln_n58_wal_mount *m){return root_change_begin(m,0,false,0,false);}
bool ln_n58_volume_raw_update_begin(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *u){
    return u&&root_change_begin(m,u,false,0,false);
}
bool ln_n58_volume_raw_boot_reset_begin(struct ln_n58_wal_mount *m){return root_change_begin(m,0,true,0,false);}
bool ln_n58_volume_raw_boot_attempt_begin(struct ln_n58_wal_mount *m,struct ln_n58_wal_boot *b){
    return b&&root_change_begin(m,0,false,b,false);
}
bool ln_n58_volume_raw_boot_healthy_begin(struct ln_n58_wal_mount *m){return root_change_begin(m,0,false,0,true);}
static bool activate_read(unsigned ce,unsigned row){
    struct ln_n58_recovery_source *s=owner.source;
    uint8_t *out[]={ACT.raw,ACT.verify};
    for(unsigned pass=0;pass<2;pass++){
        s->active=true;
        enum ln_n58_recovery_read_result result=s->read(s->context,ce,row,out[pass],owner.bytes);
        bool active=s->active;s->active=false;
        if(result!=LN_N58_RECOVERY_READ_IDLE||!active||s->unsafe_latched||!ln_n58_nand_dma_idle()){
            if(result!=LN_N58_RECOVERY_READ_FAILED||s->unsafe_latched||!ln_n58_nand_dma_idle())(void)uncertain();
            return activate_fail(3);
        }
    }
    return equal(ACT.raw,ACT.verify,owner.bytes)||activate_fail(4);
}
static bool activate_inventory(void){
    if(ACT.next<512u){
        unsigned role=ACT.next/128u,row=ACT.next%128u;
        unsigned ce=role?ACT.desired.state.anchor_bank[role-1u]:ACT.desired.state.primary_bank;
        if(!activate_read(ce,row))return false;
        unsigned first=(ACT.desired.state.apple_bytes+1535u)/1536u;
        if(role&&row>=first){
            bool blank=true;for(unsigned n=0;n<owner.bytes;n++)if(ACT.raw[n]!=255u){blank=false;break;}
            int bits=blank?-1:ln_n58_boot_page_decode(ACT.raw,owner.bytes,true,ACT.frame);
            enum ln_n58_recovery_page status=blank?LN_N58_RECOVERY_RAW_FF:bits<0?LN_N58_RECOVERY_OTHER:
                bits?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
            if(!ln_n58_recovery_scan_page(&ACT.maps,ACT.scan_epoch,role-1u,row-first,status,ACT.frame,ACT.fragment)||
               !ln_n58_context_scan_page(&ACT.context,ACT.scan_epoch,role-1u,row-first,status,ACT.frame,ACT.fragment))return activate_fail(5);
            for(unsigned n=0;n<owner.bytes;n++)ACT.raw[n]=ACT.verify[n];
        }
        if(!ln_n58_recovery_region_page(&ACT.region,ACT.scan_epoch,role,row,LN_N58_REGION_READ,
                ACT.raw,ACT.frame,ACT.projection))return activate_fail(6);
        ACT.next++;return true;
    }
    if(!activate_full_current(ACT.mount)||
       !ln_n58_recovery_region_finish(&ACT.region,ACT.scan_epoch)||ACT.region.prefix_good!=15u||
       ACT.region.prefix_bad||ACT.region.primary_tail_bad||ACT.region.unreadable||
       !ACT.region.scan.latest_mask||(ACT.region.scan.latest_mask&~7u)||
       (ACT.region.scan.latest_pristine_mask&~ACT.region.scan.latest_mask)||
       (!(ACT.repair&&ACT.phase==1u)&&(ACT.region.scan.latest_mask!=7u||ACT.region.scan.latest_pristine_mask!=7u))||
       !ln_n58_recovery_scan_finish(&ACT.maps,ACT.scan_epoch)||
       !ln_n58_context_scan_finish(&ACT.context,ACT.scan_epoch)||
       !ln_n58_recovery_scan_matches(&ACT.maps,&ACT.region.scan,&ACT.desired,7u)||
       !ln_n58_context_scan_matches(&ACT.context,&ACT.region.scan,&ACT.desired,7u))return activate_fail(7);
    for(unsigned ce=0;ce<4;ce++)if(ACT.region.prefix_corrected[ce])return activate_fail(7);
    if(ACT.phase==3u){
        if(!equal(ACT.region.scan.latest_digest,ACT.digest,32))return activate_fail(8);
        ACT.complete=true;ACT.active=false;ACT.phase=4;return true;
    }
    if(!equal(ACT.region.scan.latest_digest,ACT.source_sha256,32))return activate_fail(9);
    bool begun=(ACT.repair||ACT.offer||ACT.reset||ACT.attempt||ACT.healthy)?ln_n58_recovery_root_publish_begin(&ACT.publisher,&ACT.region.scan,ACT.wire,ACT.claim,
        1u,&ACT.maps,&ACT.context,&ACT.context,0,&ACT.work):
        ln_n58_recovery_root_activate_mount_begin(&ACT.publisher,&ACT.region.scan,ACT.wire,ACT.claim,1u,
            &ACT.maps,&ACT.context,ACT.mount,&ACT.work);
    if(!begun)return activate_fail(9);
    ACT.phase=2;ACT.sequence=0;return true;
}
static bool activate_publish(void){
    struct ln_n58_root_action a;
    if(!ln_n58_recovery_root_publish_action(&ACT.publisher,&a))return activate_fail(10);
    if(a.kind==LN_N58_ROOT_ACTION_DONE)return activate_scan_begin(true);
    if(a.sequence<=ACT.sequence||a.physical_bytes!=owner.bytes||a.member>3u)return activate_fail(11);
    ACT.sequence=a.sequence;
    struct ln_n58_root_event e={.sequence=a.sequence,.member=a.member,.ordinal=a.ordinal,.physical_bytes=a.physical_bytes};
    for(unsigned n=0;n<32;n++)e.claim[n]=a.claim[n];
    if(a.kind==LN_N58_ROOT_ACTION_IDLE)e.status=LN_N58_ROOT_OBS_IDLE;
    else{
        if(a.member>=3u||a.ordinal>=ACT.region.scan.capacity)return activate_fail(11);
        unsigned ce=ACT.desired.state.anchor_bank[a.member];
        unsigned row=(ACT.desired.state.apple_bytes+1535u)/1536u+a.ordinal;
        if(a.kind==LN_N58_ROOT_ACTION_PROGRAM){
            if(!activate_full_current(ACT.mount))return activate_fail(16);
            if(ACT.offer&&(!ln_n58_wal_update_prepared(ACT.update)||
               !equal(ACT.wire,ACT.update->work->desired_root,4096)))return activate_fail(18);
            uint8_t digest[32];hash(ACT.work.raw,owner.bytes,digest);
            if(!equal(digest,a.physical_sha256,32))return activate_fail(12);
            if(write_result(ln_n58_volume_raw_boot_program(&owner,ce,row,owner.bytes,ACT.work.raw))!=LN_N58_RECOVERY_READ_IDLE)
                return activate_fail(13);
            e.status=LN_N58_ROOT_OBS_PROGRAM;
        }else if(a.kind==LN_N58_ROOT_ACTION_EMPTY||a.kind==LN_N58_ROOT_ACTION_COPY||a.kind==LN_N58_ROOT_ACTION_VERIFY){
            if(!activate_read(ce,row))return false;
            hash(ACT.raw,owner.bytes,e.physical_sha256);
            e.status=a.kind==LN_N58_ROOT_ACTION_EMPTY?LN_N58_ROOT_OBS_RAW_FF:LN_N58_ROOT_OBS_READ;
        }else return activate_fail(14);
    }
    return ln_n58_recovery_root_publish_observe(&ACT.publisher,&e)||activate_fail(15);
}
static bool root_change_poll(struct ln_n58_wal_mount *m){
    if(!ACT.active||ACT.complete)return false;
    if(!activate_current(m))return activate_fail(16);
    if(ACT.phase==1u||ACT.phase==3u)return activate_inventory();
    if(ACT.phase==2u)return activate_publish();
    return activate_fail(17);
}
bool ln_n58_volume_raw_activate_poll(struct ln_n58_wal_mount *m){return !ACT.offer&&!ACT.reset&&!ACT.attempt&&!ACT.healthy&&root_change_poll(m);}
bool ln_n58_volume_raw_activate_complete(struct ln_n58_wal_mount *m){
    return !ACT.offer&&!ACT.reset&&!ACT.attempt&&!ACT.healthy&&ACT.complete&&!ACT.active&&ACT.phase==4u&&!ACT.error&&activate_full_current(m);
}
bool ln_n58_volume_raw_update_poll(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *u){
    return ACT.offer&&u==ACT.update&&root_change_poll(m);
}
bool ln_n58_volume_raw_update_complete(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *u){
    return ACT.offer&&u==ACT.update&&ACT.complete&&!ACT.active&&ACT.phase==4u&&!ACT.error&&activate_full_current(m);
}
bool ln_n58_volume_raw_boot_reset_poll(struct ln_n58_wal_mount *m){return ACT.reset&&root_change_poll(m);}
bool ln_n58_volume_raw_boot_attempt_poll(struct ln_n58_wal_mount *m,struct ln_n58_wal_boot *b){
    return ACT.attempt&&b==ACT.boot&&root_change_poll(m);
}
bool ln_n58_volume_raw_boot_attempt_complete(struct ln_n58_wal_mount *m,struct ln_n58_wal_boot *b,uint8_t digest[32]){
    if(!ACT.attempt||b!=ACT.boot||!ACT.complete||ACT.active||ACT.phase!=4u||ACT.error||!activate_full_current(m)||
       !separate(digest,32,&ACT,sizeof(ACT))||!separate(digest,32,&owner,sizeof(owner))||
       !separate(digest,32,m,sizeof(*m))||!separate(digest,32,m->work,sizeof(*m->work))||
       !separate(digest,32,b,sizeof(*b))||!separate(digest,32,b->work,sizeof(*b->work))||
       !separate(digest,32,b->image,b->bytes)||!separate(digest,32,b->files,sizeof(*b->files))||
       !separate(digest,32,b->files->adapter,sizeof(*b->files->adapter)))return false;
    for(unsigned n=0;n<32;n++)digest[n]=ACT.digest[n];return true;
}
bool ln_n58_volume_raw_boot_reset_complete(struct ln_n58_wal_mount *m,uint8_t digest[32]){
    if(!ACT.reset||!ACT.complete||ACT.active||ACT.phase!=4u||ACT.error||!activate_full_current(m)||
       !separate(digest,32,&ACT,sizeof(ACT))||!separate(digest,32,&owner,sizeof(owner))||
       !separate(digest,32,m,sizeof(*m))||!separate(digest,32,m->work,sizeof(*m->work)))return false;
    for(unsigned n=0;n<32;n++)digest[n]=ACT.digest[n];return true;
}
bool ln_n58_volume_raw_boot_healthy_poll(struct ln_n58_wal_mount *m){return ACT.healthy&&root_change_poll(m);}
bool ln_n58_volume_raw_boot_healthy_complete(struct ln_n58_wal_mount *m,uint8_t digest[32]){
    if(!ACT.healthy||!ACT.complete||ACT.active||ACT.phase!=4u||ACT.error||!activate_full_current(m)||
       !separate(digest,32,&ACT,sizeof(ACT))||!separate(digest,32,&owner,sizeof(owner))||
       !separate(digest,32,m,sizeof(*m))||!separate(digest,32,m->work,sizeof(*m->work)))return false;
    for(unsigned n=0;n<32;n++)digest[n]=ACT.digest[n];return true;
}
#undef ACT
