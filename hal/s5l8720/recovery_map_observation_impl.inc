static void os_map_observe_begin(void){
    uint8_t *p=(uint8_t *)&os_map_observation;
    for(unsigned n=0;n<sizeof(os_map_observation);n++)p[n]=0;
    os_map_observation.map_bytes=work.reference.bytes;
    os_map_observation.entries=(work.reference.bytes-132u)/12u;
    os_map_observation.capture_root_generation=work.region.scan.latest.state.generation;
    for(unsigned n=0;n<32;n++){
        os_map_observation.map_sha256[n]=work.reference.sha256[n];
        os_map_observation.capture_root_sha256[n]=work.region.scan.latest_digest[n];
    }
}
static void os_map_observe_page(unsigned index,const uint8_t *raw){
    if(index>=os_map_observation.entries||index>=1024u)return;
    os_map_observation.metadata[index][0]=ln_read_le32(raw);
    os_map_observation.metadata[index][1]=ln_read_le32(raw+4);
    os_map_observation.metadata[index][2]=raw[8]|((uint32_t)raw[9]<<8);
}
static bool os_map_observe_current(void){
    return os_map_observation.verified&&os_recovery_verified&&os_health_verified&&!os_quiesced&&
        os_map_observation.entries&&os_map_observation.entries<=1024u&&
        os_map_observation.map_bytes==work.reference.bytes&&
        equal(os_map_observation.map_sha256,work.reference.sha256,32)&&
        ln_n58_recovery_os_state(0)==1u&&!unsafe&&!os_update_requested&&!os_media_job.active&&
        observed_root_current()&&ln_n58_wal_io_root_current(&work.first.media,&work.region.scan,source_epoch)&&
        !work.first.media.busy&&!work.first.media.pending&&!work.first.media.mutating&&
        !work.first.io.active&&!work.source.active&&!work.source.unsafe_latched&&ln_n58_nand_dma_idle()&&
        work.native.ready&&work.native.complete&&!work.native.active&&!work.native.error&&
        !work.native.unsafe_latched&&work.native.epoch==source_epoch;
}
static bool os_map_observe_binding(void){
    return os_map_observation.epoch==source_epoch&&
        equal(os_map_observation.current_root_sha256,work.region.scan.latest_digest,32)&&
        equal(os_map_observation.base_sha256,NATIVE_WORK.data.base_sha256,32)&&
        equal(os_map_observation.lease_sha256,NATIVE_WORK.leases.selected.sha256,32);
}
static void os_map_observe_poll(void){
    if(os_map_observation.classified&&os_map_observe_binding())return;
    if(!os_map_observe_current())return;
    if(!os_map_observe_binding()){
        os_map_observation.epoch=source_epoch;os_map_observation.classified=false;
        os_map_observation.next_virtual=1;os_map_observation.matches=0;os_map_observation.first_virtual=UINT32_MAX;
        for(unsigned n=0;n<4;n++)os_map_observation.first_physical[n]=UINT16_MAX;
        for(unsigned n=0;n<32;n++){
            os_map_observation.current_root_sha256[n]=work.region.scan.latest_digest[n];
            os_map_observation.base_sha256[n]=NATIVE_WORK.data.base_sha256[n];
            os_map_observation.lease_sha256[n]=NATIVE_WORK.leases.selected.sha256[n];
        }
    }
    if(os_map_observation.classified)return;
    const struct ln_n58_wal_baseline *b=&NATIVE_WORK.baseline;
    const uint8_t *first=work.map+128u;
    /* One bounded CPU projection per foreground turn. Existing validated BASE
     * and factory checks remain intact; no NAND read or synchronous journal. */
    if(os_map_observation.next_virtual<b->usable){
        unsigned vb=os_map_observation.next_virtual++;uint16_t physical;
        if(ln_n58_wal_baseline_physical(b,first[8],vb,&physical)&&physical==ln_read_le32(first)/128u){
            os_map_observation.first_virtual=vb;os_map_observation.matches++;
        }
        return;
    }
    if(os_map_observation.matches==1u){
        for(unsigned ce=0;ce<4;ce++){
            uint16_t physical;
            if(ln_n58_wal_baseline_physical(b,ce,os_map_observation.first_virtual,&physical))
                os_map_observation.first_physical[ce]=physical;
        }
    }
    os_map_observation.classified=true;
}
bool ln_n58_recovery_os_map_observe(unsigned first,uint8_t out[1024]){
    if(!os_map_observe_current()||!os_map_observe_binding()||!os_map_observation.classified||
       first>=os_map_observation.entries||first%18u||!handoff_span(out,1024)||
       !snapshot_separate(out,1024)||!handoff_separate(out,1024,&os_boot,sizeof(os_boot))||
       !handoff_separate(out,1024,os_files,sizeof(os_files))||
       !handoff_separate(out,1024,&os_map_observation,sizeof(os_map_observation)))return false;
    for(unsigned n=0;n<1024;n++)out[n]=0;
    const uint8_t magic[8]={'L','N','N','4','R','M','O','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    ln_write_le32(out+8,1);ln_write_le32(out+12,1024);
    const uint8_t *ids[]={os_boot.image_header+36,os_boot.installation_id,work.region.scan.latest_digest,
        os_map_observation.map_sha256,os_map_observation.base_sha256,os_map_observation.lease_sha256,
        work.installation.recovery_sha256};
    for(unsigned i=0;i<7;i++)for(unsigned n=0;n<32;n++)out[16+i*32+n]=ids[i][n];
    ln_write_le64(out+240,work.region.scan.latest.state.generation);
    unsigned count=os_map_observation.entries-first;if(count>18u)count=18u;
    const uint32_t words[]={work.region.scan.latest.state.boot.generation,os_boot.boot_generation,source_epoch,
        os_map_observation.entries,first,count,os_map_observation.first_virtual,os_map_observation.matches};
    for(unsigned n=0;n<8;n++)ln_write_le32(out+248+4*n,words[n]);
    for(unsigned n=0;n<4;n++)ln_write_le32(out+280+4*n,os_map_observation.first_physical[n]);
    for(unsigned n=0;n<32;n++)out[296+n]=os_map_observation.capture_root_sha256[n];
    ln_write_le64(out+328,os_map_observation.capture_root_generation);ln_write_le32(out+336,7u);
    const struct ln_n58_wal_baseline *b=&NATIVE_WORK.baseline;
    unsigned logical=os_map_observation.metadata[0][0]/512u;
    ln_write_le32(out+340,logical);
    ln_write_le32(out+344,logical<b->logical?ln_read_le16(b->section[3]+6u*logical):UINT32_MAX);
    ln_write_le32(out+348,os_map_observation.matches==1u?b->work->owner[os_map_observation.first_virtual]:UINT32_MAX);
    for(unsigned n=0;n<count;n++){
        unsigned index=first+n;const uint8_t *slice=work.map+128u+12u*index;
        uint8_t *row=out+368u+36u*n;
        for(unsigned k=0;k<12;k++)row[k]=slice[k];
        for(unsigned k=0;k<3;k++)ln_write_le32(row+12+4*k,os_map_observation.metadata[index][k]);
        struct ln_n58_wal_baseline_source current;
        bool valid=ln_n58_wal_baseline_lookup(b,os_map_observation.metadata[index][0],&current);
        ln_write_le32(row+24,valid?current.row:UINT32_MAX);
        ln_write_le32(row+28,valid?current.sequence:UINT32_MAX);
        ln_write_le32(row+32,valid?(uint32_t)current.virtual_block|((uint32_t)current.ce<<16)|
            ((uint32_t)current.closed<<24):UINT32_MAX);
    }
    ln_write_le32(out+1020,ln_crc32(out,1020));return true;
}
