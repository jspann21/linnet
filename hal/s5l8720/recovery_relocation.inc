/* The running native OS owns this private job only after the normal block
 * queue has flushed and frozen. STAGE is already reserved CPU memory; keep
 * its first MiB (the installed R loader window) and never borrow a DMA arena.
 * Nothing here changes the frozen first stage or immutable recovery image. */
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Hashed OS code capability; neither a hardware claim nor a write grant. */
__attribute__((used,section(".native_boot_abi")))
static const uint32_t relocation_feature[]={0x344e4e4cu,0x31464c52u,1u,32u,1285u,1u,0u,0u};
enum {RELOC_DRAIN=1,RELOC_FILES,RELOC_CAPTURE,RELOC_PLAN,RELOC_WAIT,
    RELOC_PAYLOAD,RELOC_FRESH,RELOC_COMMIT,RELOC_CLOSE_DATA,RELOC_NEW_FILES,
    RELOC_NEW_CAPTURE,RELOC_REQUALIFY,RELOC_PUBLISH,RELOC_VERIFY,RELOC_DONE,RELOC_FAILED,RELOC_GC,RELOC_GC_LEASE,
    RELOC_REFRESH,RELOC_REFRESH_RECOVER};
struct os_relocation_workspace {
    struct ln_n58_relocate_plan plan;
    struct ln_n58_relocate_stage stage;
    struct ln_n58_relocate_commit commit;
    struct ln_n58_relocate_map map;
    struct ln_n58_native_rebind rebind;
    struct ln_n58_wal_files files[3];
    struct ln_n58_wal_fat adapters[3];
    uint8_t request[72],initial_root[32],expected_root[32],nonce[32];
    uint8_t refresh_child[32],refresh_seal[32];
    uint32_t refresh_epoch,refresh_targets[6];
    uint32_t phase,error,op,page,pages;
    uint8_t *buffer;
    bool io_pending,rotating,map_only,continued,refresh_attempted;
};
#define RELOC_WORK_START ((LINNET_STAGE_ADDRESS+0x00101000u+31u)&~31u)
_Static_assert(sizeof(struct os_relocation_workspace)<=
    LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY-RELOC_WORK_START,"relocation STAGE reservation");
static struct os_relocation_workspace *relocation(void){return (void *)(uintptr_t)RELOC_WORK_START;}
static void relocation_fail(unsigned why){
    struct os_relocation_workspace *r=relocation();r->error=why;r->phase=RELOC_FAILED;
    /* Keep the frozen storage service, request, DMA/source and all work. The
     * host may inspect this terminal state; it never resumes or retries it. */
}
static bool relocation_budget(void){
    const struct ln_n58_recovery_root_scan *h=&work.region.scan;
    unsigned fragments=(ln_n58_recovery_map_bytes((h->latest.recovery_bytes+4095u)/4096u)+1403u)/1404u;
    struct ln_n58_journal_plan plan;uint32_t free[3];
    if(!fragments||fragments>LN_N58_RECOVERY_MAP_FRAGMENTS||!h->complete||h->active||h->error||
       h->latest_mask!=7u||h->latest_pristine_mask!=7u||
       !ln_n58_context_capacity(h->capacity,1u,fragments))return false;
    for(unsigned n=0;n<3u;n++){
        unsigned reserve=(fragments+3u)*2u;
        if(h->free_pages[n]<reserve)return false;free[n]=h->free_pages[n]-reserve;
    }
    return ln_n58_journal_plan_map(h->capacity,free,h->latest.state.generation,1u,fragments+3u,0,true,&plan);
}
static bool relocation_collecting(void){
    if(!os_relocation_owned||!ln_storage_native_relocation_frozen())return false;
    const struct os_relocation_workspace *r=relocation();
    /* Only this exclusive pre-copy lifetime may collect from a running OS.
     * ATTEMPT/HEALTHY is already complete; preserve the confirmed Boot fields
     * through the existing typed INTENT/rebuild/CLOSE owner and fresh recovery. */
    return r->phase==RELOC_GC&&os_health_verified&&!os_update_requested&&!os_quiesced&&
        !os_media_job.active&&!work.first.media.busy&&!work.first.media.pending&&
        !work.first.media.mutating&&os_boot.slot<2u&&
        work.region.scan.latest.state.boot.confirmed_slot==os_boot.slot&&
        !work.region.scan.latest.state.boot.attempt_pending;
}
bool ln_n58_recovery_os_relocation_allowed(const uint8_t q[72]){
    if(!handoff_span(q,72u)||!snapshot_separate(q,72u)||os_relocation_owned||
       ln_read_le32(q)!=1u||ln_read_le32(q+4)!=os_boot.boot_generation||
       !equal(q+8,work.region.scan.latest_digest,32u)||ff(q+40,32u)||
       !os_health_verified||os_update_requested||os_quiesced||os_media_job.active||
       ln_n58_recovery_os_state(0)!=1u||!observed_root_current()||
       !ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)||
       work.first.media.busy||work.first.media.pending||work.first.media.mutating||
       work.first.io.active||work.source.active||!ln_n58_nand_dma_idle()||
       !ln_platform_audio_idle())return false;
    unsigned nonzero=0;for(unsigned n=0;n<32u;n++)nonzero|=q[40+n];
    unsigned current=ln_n58_recovery_os_filesystem_generation();
    if(current>=2u||!os_files[current].bound||os_files[current].poisoned||
       os_files[current].io!=&work.first.media||
       !equal(os_files[current].root_sha256,work.first.media.root_sha256,32u))return false;
    /* HEALTHY drains the pre-confirmation adapter before binding the current
     * one. Drain deliberately leaves bound+poisoned as a permanent fence;
     * that retired adapter is not a failed current filesystem. Both adapters
     * must still have no outstanding request or retained caller buffer. */
    for(unsigned n=0;n<2u;n++)if(os_files[n].bound&&
        (os_files[n].pending||os_files[n].issued||os_files[n].waiting_rotation||os_files[n].buffer))return false;
    return nonzero&&work.region.scan.latest.state.boot.confirmed_slot==os_boot.slot&&
        !work.region.scan.latest.state.boot.attempt_pending&&
        ln_n58_wal_io_buffer_available(&work.first.media,relocation(),sizeof(*relocation()));
}
/* Use the existing full-drain coordinator, with a device-derived request and
 * the retained host intent nonce. It is never an independent USB writer. The
 * post-commit caller has already finished all3 sparse HEADs and final idle. */
static bool relocation_drain(bool committed){
    struct os_relocation_workspace *r=relocation();uint8_t q[256]={0};
    static const uint8_t magic[8]={'L','N','N','4','M','C','B','1'};
    __builtin_memcpy(q,magic,8u);ln_write_le32(q+8,1u);ln_write_le32(q+12,256u);
    __builtin_memcpy(q+16,os_boot.image_header+36,32u);__builtin_memcpy(q+48,os_boot.installation_id,32u);
    __builtin_memcpy(q+80,work.region.scan.latest_digest,32u);
    ln_write_le64(q+112,work.region.scan.latest.state.generation);
    ln_write_le32(q+120,work.region.scan.latest.state.boot.generation);
    ln_write_le32(q+124,os_boot.boot_generation);ln_write_le32(q+128,source_epoch);
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,r->nonce,32u);
    ln_sha256_update(&hash,q,136u);ln_sha256_finish(&hash,q+136);
    ln_write_le32(q+252,ln_crc32(q,252u));
    if(!committed)return ln_n58_recovery_os_media_begin(q);
    if(!r->commit.complete||r->commit.active||r->commit.error||r->commit.unsafe_latched||
       !r->commit.writer_retired||work.first.media.opened||work.first.media.busy||
       work.first.media.pending||work.first.media.mutating||work.first.io.active||
       work.source.active||!ln_n58_nand_dma_idle()||os_media_job.active)return false;
    __builtin_memcpy(os_media_job.request,q,256u);
    base_retirement_digest(q,256u,os_media_job.request_sha256);
    os_media_job.goal=os_media_job.rounds=0;os_media_job.accepted=os_media_job.active=true;
    os_media_job.started=false;os_media_job.result=1u;
    os_media_job.drain_remaining=NATIVE_WORK.data.committed+NATIVE_WORK.data.base->logs;
    os_media_job.drain_merge_pending=false;os_media_job.merge_probe_epoch=0;
    return true;
}
bool ln_n58_recovery_os_relocation_begin(const uint8_t q[72]){
    if(!ln_storage_native_relocation_frozen()||!ln_n58_recovery_os_relocation_allowed(q))return false;
    /* Copy command bytes before zeroing STAGE; the parser buffer is disjoint. */
    uint8_t request[72];__builtin_memcpy(request,q,72u);
    struct os_relocation_workspace *r=relocation();uint8_t *p=(void *)r;
    for(unsigned n=0;n<sizeof(*r);n++)p[n]=0;
    __builtin_memcpy(r->request,request,72u);__builtin_memcpy(r->nonce,request+40,32u);
    __builtin_memcpy(r->initial_root,request+8,32u);os_relocation_owned=true;r->phase=RELOC_DRAIN;
    /* The old public FAT context was abandoned after block quiescence. Its
     * private, idle native adapter remains retained for C1 identity refresh;
     * poisoning it would reject that same accepted drain. Frozen storage and
     * the Link/MSC gates exclude every ordinary caller for this lifetime. */
    if(!relocation_budget()){
        r->phase=RELOC_GC;work.first.root_gc_checked=false;
        if(!media_recover()){relocation_fail(2u);return false;}
        work.first.media_resume=false;return true;
    }
    if(!relocation_drain(false)){relocation_fail(2u);return false;}return true;
}
static int relocation_io(void *context,enum ln_n58_relocate_io op,uint32_t page,unsigned pages,uint8_t *buffer){
    struct os_relocation_workspace *r=relocation();
    if(context!=r||!os_relocation_owned||unsafe||phase==R_FAILED)return -2;
    if(r->io_pending){
        if(r->op!=(unsigned)op||r->page!=page||r->pages!=pages||r->buffer!=buffer)return -2;
        struct ln_n58_wal_io_result result;
        if(!ln_n58_wal_io_take(&work.first.media,&result))return 0;
        r->io_pending=false;r->buffer=0;
        return result.unsafe_latched?-2:result.error||result.sectors_done!=pages*8u?-1:1;
    }
    if(phase!=R_MEDIA_READY)return 0;
    if(r->rotating)r->rotating=false;
    if(!pages||pages>LN_N58_WAL_RUN_PAGES||!buffer)return -1;
    if(op==LN_N58_RELOCATE_WRITE&&!ln_n58_wal_io_write_fits(&work.first.media,(uint64_t)page*8u,pages*8u)){
        fat_rotation_pages=pages;
        bool accepted=ln_n58_recovery_media_rotate();fat_rotation_pages=0;
        if(!accepted)return -1;r->rotating=true;return 0;
    }
    if(!ln_n58_wal_io_start(&work.first.media,op==LN_N58_RELOCATE_READ?LN_N58_WAL_IO_READ:LN_N58_WAL_IO_WRITE,
        (uint64_t)page*8u,pages*8u,buffer,ln_time_us(),120000000u))return -1;
    r->op=op;r->page=page;r->pages=pages;r->buffer=buffer;r->io_pending=true;return 0;
}
static int relocation_read(void *context,uint32_t page,uint8_t *buffer){
    return relocation_io(context,LN_N58_RELOCATE_READ,page,1u,buffer);
}
static unsigned relocation_backend(void *context){(void)context;return unsafe||phase==R_FAILED?2u:phase==R_MEDIA_READY?1u:0u;}
static bool relocation_no_rotation(void *context){(void)context;return false;}
static bool relocation_files(unsigned index){
    struct os_relocation_workspace *r=relocation();
    const struct ln_n58_wal_fat_backend backend={.state=relocation_backend,.rotate=relocation_no_rotation};
    return index<3u&&phase==R_MEDIA_READY&&
        ln_n58_wal_fat_bind(r->adapters+index,&work.first.media,&backend,true,192u,30000000u,&r->files[index].config)&&
        ln_n58_wal_files_begin(r->files+index,r->adapters+index,&r->files[index].config,ln_time_us(),120000000u);
}
static bool relocation_recover(bool lease){
    if(!media_recover())return false;
    if(!lease)work.first.media_resume=false;
    return true;
}
static bool relocation_capture(unsigned index){
    struct os_relocation_workspace *r=relocation();
    r->map=(struct ln_n58_relocate_map){0};
    return ln_n58_relocate_map_begin(&r->map,r->files+index,&work.first.media);
}
/* A late corrected BASE is readable but cannot authorize map publication.
 * Refresh it once through the ordinary append-only metadata publisher, with
 * no DATA/FAT/reclaim lifetime between capture and independent recovery. The
 * prepared fold must be exactly the captured BASE, not merely equivalent. */
static void relocation_refresh_digest(const struct os_relocation_workspace *r,uint8_t out[32]){
    static const uint8_t domain[]="LNN4RREF1";struct ln_sha256 h;ln_sha256_init(&h);
    ln_sha256_update(&h,domain,sizeof(domain)-1u);ln_sha256_update(&h,r->nonce,32u);
    ln_sha256_update(&h,r->map.evidence_sha256,32u);ln_sha256_update(&h,r->refresh_child,32u);
    ln_sha256_update(&h,(const uint8_t *)&r->refresh_epoch,sizeof(r->refresh_epoch));
    ln_sha256_update(&h,(const uint8_t *)r->refresh_targets,sizeof(r->refresh_targets));ln_sha256_finish(&h,out);
}
static bool relocation_refresh_sealed(const struct os_relocation_workspace *r){
    uint8_t sha[32];relocation_refresh_digest(r,sha);
    return r->refresh_attempted&&r->refresh_epoch>r->map.capture_epoch&&
        equal(sha,r->refresh_seal,32u);
}
static bool relocation_refresh_current(const struct os_relocation_workspace *r){
    const struct ln_n58_wal_publish *p=&work.first.publication;
    if(!relocation_refresh_sealed(r)||phase!=R_READY||source_epoch!=r->refresh_epoch||
       work.source.epoch!=source_epoch||unsafe||work.source.unsafe_latched||
       p->epoch!=source_epoch||p->writer!=&work.first.io||p->data!=&NATIVE_WORK.data||
       p->work!=&work.first.publish_work||p->snapshot!=publication_snapshot||
       p->error||p->unsafe_latched||p->baseline_merged||p->mutation_started||
       p->reclamation_started||p->data_reclamation_started||
       p->lease.number!=r->map.published_lease_number+1u||
       !equal(p->lease.parent_sha256,r->map.published_lease_sha256,32u)||
       !equal(p->lease.snapshot_sha256,r->map.published_base_sha256,32u)||
       !equal(p->lease_sha256,r->refresh_child,32u)||
       !equal(work.region.scan.latest_digest,r->map.root_sha256,32u))return false;
    for(unsigned n=0;n<3u;n++){
        unsigned unit=p->lease.members[n];if(unit>=p->policy.units)return false;
        const struct ln_n58_wal_unit *u=p->policy.unit+unit;uint32_t row=(uint32_t)u->block*128u;
        if(r->refresh_targets[2u*n]!=u->ce||r->refresh_targets[2u*n+1u]!=row||
           ln_n58_recovery_pins_protected(NATIVE_WORK.data.pins,u->ce,row)||
           ln_n58_recovery_pins_protected(&r->map.pins,u->ce,row))return false;
    }
    return true;
}
static bool relocation_refresh_begin(void){
    struct os_relocation_workspace *r=relocation();
    if(r->refresh_attempted||!ln_storage_native_relocation_frozen()||os_media_job.active||
       phase!=R_READY||!ln_n58_relocate_map_refresh_eligible(&r->map,&work.native)||
       !native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       !ln_n58_recovery_installation_matches(&work.installation,&work.region.scan.latest)||
       work.first.media.opened||work.first.media.busy||work.first.media.pending||work.first.media.mutating||
       work.first.media.fenced||work.first.media.unsafe_latched||work.first.io.active||
       work.source.active||!ln_n58_nand_dma_idle())return false;
    /* Consuming a failed attempt is deliberate; never retry its epoch. */
    r->refresh_attempted=true;r->refresh_epoch=source_epoch;
    uint32_t consumed=work.first.io.consumed_epoch;
    work.first.io=(struct ln_n58_wal_writer){.source=&work.source,.frozen=true,.consumed_epoch=consumed};
    work.first.media_requested=true;work.first.media_resume=false;
    if(!ln_n58_volume_raw_writer_bind_mount(&work.source,&work.first.io,&work.native)||
       !ln_n58_wal_publish_begin(&work.first.publication,&NATIVE_WORK.leases,&NATIVE_WORK.heads,&NATIVE_WORK.data,
            &work.first.io,publication_snapshot,sizeof(publication_snapshot),&work.first.publish_work))return false;
    /* begin prepares RAM and consumes the epoch, but has issued no PROGRAM. */
    const struct ln_n58_wal_publish *p=&work.first.publication;
    __builtin_memcpy(r->refresh_child,p->lease_sha256,32u);
    for(unsigned n=0;n<3u;n++){
        unsigned unit=p->lease.members[n];if(unit>=p->policy.units)return false;
        r->refresh_targets[2u*n]=p->policy.unit[unit].ce;
        r->refresh_targets[2u*n+1u]=(uint32_t)p->policy.unit[unit].block*128u;
    }
    relocation_refresh_digest(r,r->refresh_seal);
    return relocation_refresh_current(r);
}
static bool relocation_admit_map(void){
    struct os_relocation_workspace *r=relocation();
    if(equal(r->map.reference.sha256,work.region.scan.latest.map.sha256,32u)){
        __builtin_memcpy(r->expected_root,work.region.scan.latest_digest,32u);r->phase=RELOC_DONE;return true;
    }
    if(!relocation_budget()||!ln_n58_volume_raw_rebind_begin(&r->map,&r->rebind))return false;
    r->phase=RELOC_PUBLISH;return true;
}
bool ln_n58_recovery_os_relocation_continue(const uint8_t nonce[32],const uint8_t plan[32]){
    if(!os_relocation_owned||!handoff_span(nonce,32u)||!handoff_span(plan,32u))return false;
    struct os_relocation_workspace *r=relocation();
    if(!equal(nonce,r->nonce,32u)||!equal(plan,r->plan.after_sha256,32u))return false;
    if(r->continued)return r->phase!=RELOC_FAILED;
    if(r->phase!=RELOC_WAIT||!relocation_budget()||!ln_n58_relocate_plan_valid(&r->plan)||
       !ln_n58_relocate_stage_begin(&r->stage,&r->plan,source_epoch,work.region.scan.latest.recovery_sha256,
            relocation_io,r))return false;
    r->continued=true;r->phase=RELOC_PAYLOAD;return true;
}
static void os_relocation_poll(void){
    if(!os_relocation_owned)return;
    struct os_relocation_workspace *r=relocation();
    if(r->phase==RELOC_DONE||r->phase==RELOC_FAILED)return;
    if(unsafe||phase==R_FAILED){relocation_fail(3u);return;}
    switch(r->phase){
    case RELOC_GC:
        if(phase!=R_READY||!work.first.root_gc_checked)return;
        if(!relocation_collecting()||!relocation_budget()){relocation_fail(22u);return;}
        work.first.media_resume=true;r->phase=RELOC_GC_LEASE;return;
    case RELOC_GC_LEASE:
        if(phase!=R_MEDIA_READY)return;
        if(!relocation_budget()||!os_media_refresh_adapter()||!relocation_drain(false)){relocation_fail(23u);return;}
        r->phase=RELOC_DRAIN;return;
    case RELOC_DRAIN:case RELOC_CLOSE_DATA:
        if(os_media_job.active)return;
        if(os_media_job.result!=2u||NATIVE_WORK.data.committed||NATIVE_WORK.data.base->logs||phase!=R_MEDIA_READY){relocation_fail(4u);return;}
        if(!relocation_files(r->phase==RELOC_DRAIN?0u:2u)){relocation_fail(5u);return;}
        r->phase=r->phase==RELOC_DRAIN?RELOC_FILES:RELOC_NEW_FILES;return;
    case RELOC_FILES:case RELOC_FRESH:case RELOC_NEW_FILES:{
        if(phase!=R_MEDIA_READY)return;
        unsigned index=r->phase==RELOC_FILES?0u:r->phase==RELOC_FRESH?1u:2u;
        struct ln_n58_wal_files *files=r->files+index;
        if(!files->started){if(!relocation_files(index))relocation_fail(6u);return;}
        ln_n58_wal_files_poll(files,ln_time_us());
        if(files->active)return;
        if(files->error||!files->complete){relocation_fail(7u);return;}
        if(index==1u){
            if(!relocation_budget()||!ln_n58_relocate_commit_begin(&r->commit,&r->stage,files,&work.first.media)){relocation_fail(8u);return;}
            r->phase=RELOC_COMMIT;
        }else{
            if(!relocation_capture(index)){relocation_fail(9u);return;}
            r->phase=index?RELOC_NEW_CAPTURE:RELOC_CAPTURE;
        }return;
    }
    case RELOC_CAPTURE:case RELOC_NEW_CAPTURE:
        ln_n58_relocate_map_poll(&r->map);
        if(r->map.active)return;
        if(r->map.complete){
            r->map_only=r->phase==RELOC_CAPTURE;
            if(!ln_n58_relocate_map_retire(&r->map)||!relocation_recover(false)){relocation_fail(10u);return;}
            r->phase=RELOC_REQUALIFY;return;
        }
        if(r->phase!=RELOC_CAPTURE||r->map.pending||r->map.error!=LN_FAT32_UNSUPPORTED){relocation_fail(11u);return;}
        if(!ln_n58_relocate_plan_begin(&r->plan,&r->files[0].fat,r->files[0].file+2,
            work.first.publication.policy.context.media_first_page,relocation_read,r,LN_N58_WAL_RUN_PAGES)){
            relocation_fail(12u);return;
        }
        r->phase=RELOC_PLAN;return;
    case RELOC_PLAN:
        ln_n58_relocate_plan_poll(&r->plan);
        if(r->plan.active)return;
        if(!r->plan.complete||r->plan.error){relocation_fail(13u);return;}
        r->phase=RELOC_WAIT;return;
    case RELOC_WAIT:return;
    case RELOC_PAYLOAD:
        ln_n58_relocate_stage_poll(&r->stage);
        if(r->stage.active)return;
        if(!r->stage.complete||r->stage.error||r->stage.unsafe_latched||r->io_pending||
           !ln_n58_wal_fat_drain(r->adapters)||!relocation_recover(true)){relocation_fail(14u);return;}
        r->phase=RELOC_FRESH;return;
    case RELOC_COMMIT:
        ln_n58_relocate_commit_poll(&r->commit,ln_time_us());
        if(r->commit.active)return;
        if(!r->commit.complete||r->commit.error||r->commit.unsafe_latched||!relocation_drain(true)){relocation_fail(15u);return;}
        r->phase=RELOC_CLOSE_DATA;return;
    case RELOC_REQUALIFY:
        if(phase!=R_READY)return;
        if(!ln_n58_relocate_map_requalify(&r->map,&work.native)){
            if(!relocation_refresh_begin()){relocation_fail(16u);return;}
            r->phase=RELOC_REFRESH;return;
        }
        if(!relocation_admit_map())relocation_fail(17u);return;
    case RELOC_REFRESH:{
        if(!relocation_refresh_current(r)){relocation_fail(24u);return;}
        struct ln_n58_wal_publish *p=&work.first.publication;
        if(p->active){if(!ln_n58_wal_publish_step(p,source_epoch))relocation_fail(25u);return;}
        if(!p->complete||p->phase!=LN_N58_WAL_PUBLISH_DONE||p->verified_leases!=7u||
           p->verified_base[0]!=p->parts||p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
           work.first.io.active||work.source.active||!ln_n58_nand_dma_idle()||
           !relocation_recover(false)){relocation_fail(26u);return;}
        r->phase=RELOC_REFRESH_RECOVER;return;
    }
    case RELOC_REFRESH_RECOVER:
        if(phase!=R_READY)return;
        if(!relocation_refresh_sealed(r)||
           !ln_n58_relocate_map_requalify_refreshed(&r->map,&work.native,r->refresh_child,r->refresh_epoch)){
            relocation_fail(27u);return;
        }
        if(!relocation_admit_map())relocation_fail(17u);return;
    case RELOC_PUBLISH:
        if(!ln_n58_volume_raw_rebind_complete(&r->rebind)){
            if(!ln_n58_volume_raw_rebind_poll(&r->rebind))relocation_fail(18u);return;
        }
        __builtin_memcpy(r->expected_root,r->rebind.desired_sha256,32u);
        if(!root_gc_recover(false)){relocation_fail(19u);return;}
        r->phase=RELOC_VERIFY;return;
    case RELOC_VERIFY:
        if(phase!=R_READY)return;
        if(!equal(r->expected_root,work.region.scan.latest_digest,32u)||
           !ln_n58_wal_mount_active_root_repair(&work.native,source_epoch)||
           !ln_n58_recovery_scan_matches(&work.maps,&work.region.scan,&work.region.scan.latest,7u)||
           !equal(work.region.scan.latest.map.sha256,r->map.reference.sha256,32u)||
           work.source.active||!ln_n58_nand_dma_idle()){relocation_fail(20u);return;}
        r->phase=RELOC_DONE;return;
    default:relocation_fail(21u);return;
    }
}
unsigned ln_n58_recovery_os_relocation_state(void){
    if(!os_relocation_owned)return 0;
    const struct os_relocation_workspace *r=relocation();
    return r->phase==RELOC_FAILED||unsafe||phase==R_FAILED?5u:r->phase==RELOC_DONE?4u:
        r->phase==RELOC_WAIT?2u:r->phase<RELOC_PAYLOAD||r->phase==RELOC_GC||r->phase==RELOC_GC_LEASE?1u:3u;
}
bool ln_n58_recovery_os_relocation_observe(uint8_t out[512]){
    if(!snapshot_separate(out,512u)||!handoff_separate(out,512u,relocation(),sizeof(*relocation())))return false;
    uint8_t wire[512]={0};static const uint8_t magic[8]={'L','N','N','4','R','L','C','1'};
    __builtin_memcpy(wire,magic,8u);ln_write_le32(wire+8,1u);ln_write_le32(wire+12,512u);
    ln_write_le32(wire+16,ln_n58_recovery_os_relocation_state());
    ln_write_le32(wire+28,source_epoch);ln_write_le32(wire+32,work.region.scan.latest.state.boot.generation);
    ln_write_le32(wire+36,os_boot.boot_generation);ln_write_le32(wire+496,relocation_budget()?1u:0u);
    __builtin_memcpy(wire+64,os_boot.installation_id,32u);__builtin_memcpy(wire+96,os_boot.image_header+36,32u);
    __builtin_memcpy(wire+160,work.region.scan.latest_digest,32u);
    __builtin_memcpy(wire+320,work.region.scan.latest.recovery_sha256,32u);
    ln_write_le32(wire+352,work.region.scan.latest.recovery_bytes);
    for(unsigned n=0;n<3u;n++)ln_write_le32(wire+484+4u*n,work.region.scan.free_pages[n]);
    if(os_relocation_owned){
        const struct os_relocation_workspace *r=relocation();
        ln_write_le32(wire+20,r->phase);ln_write_le32(wire+24,r->error);
        ln_write_le32(wire+40,(unsafe||work.source.unsafe_latched?1u:0u)|(r->map_only?2u:0u));
        ln_write_le32(wire+44,r->stage.verified);ln_write_le32(wire+48,r->plan.destination);
        ln_write_le32(wire+52,r->plan.count);ln_write_le32(wire+56,r->plan.metadata_count);
        ln_write_le32(wire+60,r->plan.file.cluster);
        __builtin_memcpy(wire+128,r->initial_root,32u);__builtin_memcpy(wire+192,r->nonce,32u);
        __builtin_memcpy(wire+224,r->plan.after_sha256,32u);__builtin_memcpy(wire+256,r->map.reference.sha256,32u);
        __builtin_memcpy(wire+288,r->expected_root,32u);
        for(unsigned n=0;n<r->plan.metadata_count&&n<32u;n++)ln_write_le32(wire+356+4u*n,r->plan.metadata_pages[n]);
    }
    ln_write_le32(wire+508,ln_crc32(wire,508u));__builtin_memcpy(out,wire,512u);return true;
}
#else
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static void os_relocation_poll(void){}
static bool relocation_collecting(void){return false;}
static bool relocation_budget(void){return false;}
#endif
bool ln_n58_recovery_os_relocation_allowed(const uint8_t q[72]){(void)q;return false;}
bool ln_n58_recovery_os_relocation_begin(const uint8_t q[72]){(void)q;return false;}
bool ln_n58_recovery_os_relocation_continue(const uint8_t n[32],const uint8_t p[32]){(void)n;(void)p;return false;}
unsigned ln_n58_recovery_os_relocation_state(void){return 0;}
bool ln_n58_recovery_os_relocation_observe(uint8_t out[512]){(void)out;return false;}
#endif
