/* Private retained PREFIX fault export and explicit, identity-bound restart.
 * Included only by recovery.c after its first-terminal C2 capture helpers. */
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
static bool reclaim_fault_restart_requested;
static bool reclaim_fault_idle(void){
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    if(!os_started||!os_root_admitted||!os_recovery_verified||!os_health_verified||os_quiesced||unsafe||
       phase!=R_FAILED||error!=48u||!os_media_job.accepted||!os_media_job.started||os_update_requested||
       !observed_root_current()||work.region.scan.latest_mask!=7u||work.region.scan.latest_pristine_mask!=7u||
       work.source.active||work.source.unsafe_latched||work.first.io.active||work.first.io.unsafe_latched||
       work.first.io.source!=&work.source||work.first.media.busy||work.first.media.pending||
       work.first.media.mutating||work.first.media.unsafe_latched||p->active||!p->complete||p->error||p->unsafe_latched||
       p->verified_leases!=7u||p->writer!=&work.first.io||p->epoch!=source_epoch||!p->policy.units||p->policy.units>80u||
       m->live!=p||m->work!=&work.first.media_reclaim_work||m->epoch!=source_epoch||
       m->phase!=LN_N58_WAL_RECLAIM_FAILED||m->error!=4u||m->active||m->complete||m->paused||m->unsafe_latched||
       m->erased||m->verified||!m->first_mismatch_valid||m->member>=3u||m->first_member>=3u||
       !p->parts||p->parts>64u||m->index>p->parts||m->first_index>p->parts||
       (p->physical_bytes!=4224u&&p->physical_bytes!=4314u)||m->first_bytes!=p->physical_bytes||
       m->first_difference>=m->first_bytes||!m->prefix_samples||m->prefix_samples>4u||
       m->prefix_mismatches!=2u||m->prefix_matches||
       work.first.media_data.active||work.first.media_data.unsafe_latched||NATIVE_WORK.data.unsafe_latched||
       work.first.media_resume||work.first.update_stage.active||work.first.update_stage.pending||
       work.first.system.active||work.first.system.pending||!ln_n58_nand_dma_idle())return false;
    for(unsigned n=0;n<3u;n++)if(p->lease.members[n]>=p->policy.units)return false;
    const struct ln_n58_wal_unit *u=p->policy.unit+p->lease.members[m->first_member];
    if(u->ce>=4u||u->block>=8192u||m->first_ce!=u->ce||m->first_row!=(uint32_t)u->block*128u+m->first_index)return false;
    u=p->policy.unit+p->lease.members[m->member];if(u->ce>=4u||u->block>=8192u)return false;
    struct ln_n58_wal_fat *a=os_files+ln_n58_recovery_os_filesystem_generation();
    if(!a->bound||a->pending||a->issued||a->buffer||a->io!=&work.first.media)return false;
    uint8_t wire[320];const volatile uint8_t *saved=(const volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xc00u);
    for(unsigned n=0;n<320u;n++)wire[n]=saved[n];
    return media_fault_record_current(wire)&&equal(wire+48,os_boot.installation_id,32)&&
        equal(wire+80,work.region.scan.latest_digest,32)&&
        ln_read_le64(wire+112)==work.region.scan.latest.state.generation&&
        ln_read_le32(wire+124)==source_epoch&&ln_read_le32(wire+164)==48u&&ln_read_le32(wire+300)==1u;
}
static const uint8_t *reclaim_fault_view(unsigned view){
    const struct ln_n58_wal_reclaim_work *w=&work.first.media_reclaim_work;
    return view==0?w->encoded:view==1?w->readback:view==2?w->first_expected:w->first_actual;
}
static void reclaim_fault_hash(unsigned first,unsigned count,uint8_t out[32]){
    uint8_t padding[128];for(unsigned n=0;n<128u;n++)padding[n]=255;
    unsigned bytes=work.first.media_metadata.first_bytes;struct ln_sha256 hash;ln_sha256_init(&hash);
    for(unsigned n=first;n<first+count;n++){
        ln_sha256_update(&hash,reclaim_fault_view(n),bytes);ln_sha256_update(&hash,padding,4352u-bytes);
    }
    ln_sha256_finish(&hash,out);
}
static void reclaim_fault_header(uint8_t wire[512]){
    for(unsigned n=0;n<512u;n++)wire[n]=0;
    static const uint8_t magic[8]={'L','N','N','4','R','P','F','1'};
    for(unsigned n=0;n<8u;n++)wire[n]=magic[n];ln_write_le32(wire+8,1);ln_write_le32(wire+12,4096);
    for(unsigned n=0;n<32u;n++){
        wire[16+n]=os_boot.image_header[36+n];wire[48+n]=os_boot.installation_id[n];
        wire[80+n]=work.region.scan.latest_digest[n];wire[128+n]=os_media_job.request[136+n];
    }
    ln_write_le64(wire+112,work.region.scan.latest.state.generation);
    ln_write_le32(wire+120,os_boot.boot_generation);ln_write_le32(wire+124,source_epoch);
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata;
    const struct ln_n58_wal_unit *u=m->live->policy.unit+m->live->lease.members[m->member];
    const uint32_t words[]={phase,error,m->epoch,m->member,m->index,u->ce,(uint32_t)u->block*128u+m->index,
        m->first_member,m->first_index,m->first_ce,m->first_row,m->first_bytes,m->first_difference,
        m->prefix_samples,m->prefix_mismatches,1};
    for(unsigned n=0;n<16u;n++)ln_write_le32(wire+160+4u*n,words[n]);
    for(unsigned n=0;n<4u;n++)reclaim_fault_hash(n,1,wire+224+32u*n);
}
#endif
bool ln_n58_recovery_os_reclaim_fault_export(unsigned chunk,uint8_t out[4096]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(chunk>=5u||!handoff_span(out,4096)||!handoff_separate(out,4096,&work,sizeof(work))||
       !handoff_separate(out,4096,&os_boot,sizeof(os_boot))||
       !handoff_separate(out,4096,&os_media_job,sizeof(os_media_job))||!reclaim_fault_idle())return false;
    uint8_t header[512];reclaim_fault_header(header);
    unsigned offset=chunk*3580u,take=17408u-offset;if(take>3580u)take=3580u;
    ln_write_le32(header+352,chunk);ln_write_le32(header+356,5);ln_write_le32(header+360,17408);
    ln_write_le32(header+364,offset);ln_write_le32(header+368,take);ln_write_le32(header+372,4);
    for(unsigned n=0;n<4096u;n++)out[n]=0;
    for(unsigned n=0;n<512u;n++)out[n]=header[n];
    for(unsigned n=0;n<take;n++){
        unsigned at=offset+n,view=at/4352u,index=at%4352u;
        out[512+n]=index<work.first.media_metadata.first_bytes?reclaim_fault_view(view)[index]:255u;
    }
    ln_write_le32(out+4092,ln_crc32(out,4092));return true;
#else
    (void)chunk;(void)out;return false;
#endif
}
bool ln_n58_recovery_os_reclaim_fault_restart(const uint8_t request[256]){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    static const uint8_t magic[8]={'L','N','N','4','R','F','R','1'};
    if(!handoff_span(request,256)||!handoff_separate(request,256,&work,sizeof(work))||
       !handoff_separate(request,256,&os_boot,sizeof(os_boot))||
       !handoff_separate(request,256,&os_media_job,sizeof(os_media_job))||
       !equal(request,magic,8)||ln_read_le32(request+8)!=1u||ln_read_le32(request+12)!=256u||
       ln_read_le32(request+252)!=ln_crc32(request,252)||!reclaim_fault_idle())return false;
    for(unsigned n=224;n<252u;n++)if(request[n])return false;
    uint8_t header[512],digest[32];reclaim_fault_header(header);
    if(!equal(request+16,header+16,144))return false;
    reclaim_fault_hash(0,4,digest);if(!equal(request+160,digest,32))return false;
    base_retirement_digest(header,352,digest);if(!equal(request+192,digest,32))return false;
    /* Only a software restart flag. MSC waits for its CSW, transport drain,
     * clean host buffer, quiet bus and this same known-idle proof again. */
    reclaim_fault_restart_requested=true;return true;
#else
    (void)request;return false;
#endif
}
