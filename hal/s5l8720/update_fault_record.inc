/* The inactive-slot updater and ordinary ATA writer are exclusive owners.
 * Share the fixed 416-byte retained IO slot, with a distinct diagnostic tag.
 * This record supplies no reset, filesystem, lease or publication authority. */
static bool update_fault_admitted,update_fault_captured;
static bool update_fault_is_metadata(const uint8_t wire[416],unsigned running,const uint8_t root[32]){
    static const uint8_t magic[8]={'L','N','N','4','U','P','F','1'},build[32]=LINNET_BUILD_ID_BYTES;
    const struct ln_n58_wal_update *u=&work.first.update_stage;
    return u->started&&equal(wire,magic,8)&&ln_read_le32(wire+8)==2u&&ln_read_le32(wire+12)==416u&&
        equal(wire+16,build,32)&&equal(wire+48,work.installation.id,32)&&equal(wire+80,root,32)&&
        equal(wire+112,u->image_sha256,32)&&ln_read_le32(wire+156)==running&&
        ln_read_le32(wire+160)==4u&&ln_read_le32(wire+248)==u->bytes&&ln_read_le32(wire+252)==u->slot&&
        ln_read_le32(wire+412)==ln_crc32(wire,412);
}
enum { UPDATE_FAULT_BEGIN=1,UPDATE_FAULT_DRAIN=2,UPDATE_FAULT_RETIRE=3 };
static void update_fault_begin(void){
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xa40u);
    update_fault_admitted=true;update_fault_captured=false;
    /* A successfully admitted request starts a new diagnostic lifetime. The
     * host saves completed diagnostics before submitting that request. */
    for(unsigned n=0;n<8u;n++)saved[n]=0;
    ln_arm1176_barrier();
}
static void update_fault_capture(unsigned site){
    if(!update_fault_admitted||update_fault_captured||site<1u||site>3u)return;
    const struct ln_n58_wal_update *u=&work.first.update_stage;
    const struct ln_n58_wal_fat *a=&work.first.files;
    const struct ln_fat32 *f=&work.first.system.fat;
    const struct ln_n58_wal_io *s=&work.first.media;
    const struct ln_n58_wal_mutate *t=&s->transaction[s->slot<2u?s->slot:0u];
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    const uint8_t *root=u->started?u->root_sha256:work.region.scan.latest_digest;
    unsigned running=0;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(os_started)running=os_boot.boot_generation;
#endif
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xa40u);
    uint8_t previous[416];for(unsigned n=0;n<416u;n++)previous[n]=saved[n];
    if(update_fault_is_metadata(previous,running,root)){update_fault_captured=true;return;}
    static const uint8_t io_magic[8]={'L','N','N','4','S','I','O','1'};
    if(equal(previous,io_magic,8)&&(ln_read_le32(previous+8)>=1u&&ln_read_le32(previous+8)<=5u)&&
       ln_read_le32(previous+12)==416u&&equal(previous+16,build,32)&&
       equal(previous+48,work.installation.id,32)&&equal(previous+80,root,32)&&
       ln_read_le32(previous+128)==running&&ln_read_le32(previous+412)==ln_crc32(previous,412)){
        /* Keep an earlier inner IO failure from this admitted request. */
        update_fault_captured=true;return;
    }
    uint8_t wire[416]={0};static const uint8_t magic[8]={'L','N','N','4','U','P','F','1'};
    for(unsigned n=0;n<8u;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,1);ln_write_le32(wire+12,416);
    for(unsigned n=0;n<32u;n++){
        wire[16+n]=build[n];wire[48+n]=work.installation.id[n];wire[80+n]=root[n];
        if(u->started)wire[112+n]=u->image_sha256[n];
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
        else if(repair_image_requested)wire[112+n]=repair_image_sha256[n];
#endif
    }
    ln_write_le64(wire+144,work.region.scan.latest.state.generation);
    ln_write_le32(wire+152,work.region.scan.latest.state.boot.generation);
    ln_write_le32(wire+156,running);
    const struct ln_n58_wal_publish *p=&work.first.publication;
    const struct ln_n58_wal_reclaim *m=&work.first.media_metadata;
    uint32_t backend[4];ln_n58_volume_raw_write_diagnostics(backend);
    bool base=NATIVE_WORK.data.base==&NATIVE_WORK.baseline;
    const uint32_t values[]={source_epoch,phase,error,unsafe,ln_time_us(),u->phase,u->error,
        u->started?u->bytes:work.first.install_bytes,u->offset,u->chunk,u->started?u->slot:work.first.install_slot,
        (u->started?1u:0u)|(u->active?2u:0u)|(u->pending?4u:0u)|(u->complete?8u:0u)|(u->canceled?16u:0u)|(u->retired?32u:0u),
        (uint32_t)f->result,f->transferred,f->state,f->epoch,f->generation,f->mounted,
        (a->bound?1u:0u)|(a->pending?2u:0u)|(a->issued?4u:0u)|(a->poisoned?8u:0u)|(a->waiting_rotation?16u:0u)|(a->writable?32u:0u),
        a->op,a->sectors,a->completed,a->rotation_epoch,a->generation,s->epoch,
        (s->opened?1u:0u)|(s->busy?2u:0u)|(s->pending?4u:0u)|(s->mutating?8u:0u)|(s->fenced?16u:0u)|(s->unsafe_latched?32u:0u),
        s->op,s->completed,s->result.error,s->result.detail,s->result.sectors_done,
        (s->result.fenced?1u:0u)|(s->result.unsafe_latched?2u:0u),t->phase,t->error,
        (t->active?1u:0u)|(t->complete?2u:0u)|(t->unsafe_latched?4u:0u)|(t->adopted?8u:0u),
        t->head_phase,t->member,t->unit,t->page,t->lpn,t->generation,
        backend[0],backend[1],backend[2],backend[3],p->phase,p->error,p->parts,p->head_generation,p->verified_leases,
        (p->active?1u:0u)|(p->complete?2u:0u)|(p->unsafe_latched?4u:0u)|(p->pending_head?8u:0u)|(p->head_failed?16u:0u),
        m->phase,m->error,(m->active?1u:0u)|(m->complete?2u:0u)|(m->paused?4u:0u)|(m->unsafe_latched?8u:0u),
        work.native.phase,work.native.error,NATIVE_WORK.data.committed,base?NATIVE_WORK.baseline.logs:UINT32_MAX,
        u->epoch,site,(u->adapter==a?1u:0u)|(u->fat==f?2u:0u)|(s->slot<2u?4u:0u)|(base?8u:0u)|
            (equal(root,work.region.scan.latest_digest,32)?16u:0u),u->generation,
        equal(a->root_sha256,root,32)};
    _Static_assert(sizeof(values)==63u*4u,"retained update fault layout");
    for(unsigned n=0;n<63u;n++)ln_write_le32(wire+160u+4u*n,values[n]);
    ln_write_le32(wire+412,ln_crc32(wire,412));
    for(unsigned n=0;n<8u;n++)saved[n]=0;
    for(unsigned n=8;n<416u;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8u;n++)saved[n]=wire[n];ln_arm1176_barrier();
    update_fault_captured=true;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Exact update/publisher/callback binding before fail() abandons the source.
 * All samples come from existing readbacks. No NAND call or write grant. */
static void update_fault_metadata85(unsigned why){
    const struct ln_n58_wal_update *u=&work.first.update_stage;
    const struct ln_n58_wal_publish *p=&work.first.publication;
    if(why!=46u||!os_started||!os_update_requested||!update_fault_admitted||update_fault_captured||
       !u->started||u->slot>=2u||u->adapter!=&work.first.files||u->fat!=&work.first.system.fat||
       p->phase!=LN_N58_WAL_PUBLISH_FAILED||p->error!=2u||p->failed_phase!=LN_N58_WAL_PUBLISH_PROGRAM||
       p->work!=&work.first.publish_work||p->epoch!=source_epoch||p->member>=3u||
       !p->parts||p->parts>LN_N58_WAL_SNAPSHOT_PARTS||p->index>=(p->lease_phase?1u:p->parts)||
       p->policy.units>80u||p->lease.members[p->member]>=p->policy.units)return;
    const struct ln_n58_wal_unit *unit=p->policy.unit+p->lease.members[p->member];
    uint32_t row=(uint32_t)unit->block*128u+(p->lease_phase?p->parts:p->index),backend[4];
    ln_n58_volume_raw_write_diagnostics(backend);
    struct ln_n58_nand_write_fault fault;
    if(backend[0]!=1u||backend[1]!=unit->ce||backend[2]!=row||backend[3]!=85u||
       !ln_n58_nand_write_fault_snapshot(unit->ce,row,p->work->encoded,p->physical_bytes,&fault)||
       !equal(fault.expected_sha256,p->encoded_sha256,32)||
       (fault.stage!=1u&&fault.stage!=2u&&fault.stage!=5u&&fault.stage!=6u))return;
    uint8_t wire[416]={0};static const uint8_t magic[8]={'L','N','N','4','U','P','F','1'},build[32]=LINNET_BUILD_ID_BYTES;
    for(unsigned n=0;n<8u;n++)wire[n]=magic[n];
    ln_write_le32(wire+8,2u);ln_write_le32(wire+12,416u);
    for(unsigned n=0;n<32u;n++){
        wire[16+n]=build[n];wire[48+n]=work.installation.id[n];wire[80+n]=u->root_sha256[n];
        wire[112+n]=u->image_sha256[n];wire[284+n]=fault.expected_sha256[n];
        wire[316+n]=fault.source_sha256[n];wire[348+n]=fault.raw_sha256[n];wire[380+n]=fault.first_raw_sha256[n];
    }
    ln_write_le64(wire+144,work.region.scan.latest.state.generation);
    ln_write_le32(wire+152,work.region.scan.latest.state.boot.generation);ln_write_le32(wire+156,os_boot.boot_generation);
    const uint32_t values[]={4u,source_epoch,phase,why,p->phase,p->error,p->failed_phase,p->member,p->index,p->parts,
        p->lease_phase,p->physical_bytes,backend[0],backend[1],backend[2],backend[3],fault.stage,fault.pass,
        fault.first_pass,fault.sample_mask,fault.first_difference,fault.difference,u->bytes,u->slot,u->epoch,u->offset,u->chunk,
        p->verified_base[0],p->verified_base[1],p->verified_base[2],p->verified_leases};
    _Static_assert(sizeof(values)==31u*4u,"metadata update failure layout");
    for(unsigned n=0;n<31u;n++)ln_write_le32(wire+160u+4u*n,values[n]);
    ln_write_le32(wire+412,ln_crc32(wire,412));
    volatile uint8_t *saved=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0xa40u);
    /* Preserve an earlier inner fault even if its caller has not yet set the
     * request-local captured flag. Admission already cleared the old lifetime. */
    uint8_t previous[416];for(unsigned n=0;n<416u;n++)previous[n]=saved[n];
    static const uint8_t io_magic[8]={'L','N','N','4','S','I','O','1'};
    if((equal(previous,io_magic,8)&&(ln_read_le32(previous+8)>=1u&&ln_read_le32(previous+8)<=5u)&&
        ln_read_le32(previous+12)==416u&&equal(previous+16,build,32)&&equal(previous+48,work.installation.id,32)&&
        equal(previous+80,u->root_sha256,32)&&ln_read_le32(previous+128)==os_boot.boot_generation&&
        ln_read_le32(previous+412)==ln_crc32(previous,412))||
       update_fault_is_metadata(previous,os_boot.boot_generation,u->root_sha256)){update_fault_captured=true;return;}
    for(unsigned n=0;n<8u;n++)saved[n]=0;
    for(unsigned n=8;n<416u;n++)saved[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8u;n++)saved[n]=wire[n];ln_arm1176_barrier();
    update_fault_captured=true;
}
#endif
