#include "targets/nano4g-n58s/bootstrap/recovery_drain_controller.h"
#include "targets/nano4g-n58s/bootstrap/recovery_drain_root.h"
#include "targets/nano4g-n58s/bootstrap/initial_quarantine.h"
#include "targets/nano4g-n58s/bootstrap/ftl_control.h"

struct drain_controller_workspace {
    struct ln_n58_drain_controller_work controller;
    struct ln_n58_drain_reference reference;
    uint8_t wire[LN_N58_PLAN_STORED_MAX];
    uint64_t seen[3];
    struct ln_n58_drain_save save;
    struct ln_n58_drain_root_work root;
    struct ln_n58_drain_legacy_layout layout;
    uint32_t pack_table[LN_N58_PLAN_PACK_SLOTS];
    uint8_t bundle[LN_N58_PLAN_EXPANDED_MAX];
    uint16_t original_group[4];
    struct ln_n58_ftl_control control_census;
    unsigned control_epoch;
    bool control_scanning;
};
_Static_assert(sizeof(struct drain_controller_workspace)<=LN_N58_CODEC_BYTES,
    "Stock writeback must fit in the Nano codec workspace");

static struct drain_controller_workspace *drain_workspace(void){
    return (void *)(uintptr_t)LN_N58_CODEC_START;
}

/* First failure only, outside the reused codec workspace. All evidence comes
 * from retained CPU buffers; this must never perform additional device I/O. */
static void drain_failure_capture(unsigned why){
    if(apple_storage_fault[0])return;
    struct drain_controller_workspace *d=drain_workspace();
    uint32_t *f=apple_storage_fault;
    for(unsigned n=1;n<15;n++)f[n]=UINT32_MAX;
    f[1]=phase;f[2]=drain_gate;f[3]=why;f[4]=next;f[5]=source_epoch;
    if(phase==R_DRAIN_BUILD&&drain_gate>=200u&&drain_gate<=207u){
        bool current=drain_gate>=205u;
        const uint8_t *raw=current?NATIVE_WORK.data_work.raw:work.raw;
        uint32_t lpn=d->layout.r_logical*512u+(next?next-1u:0u);
        struct ln_n58_wal_baseline_source source;
        f[6]=current?NATIVE_WORK.data.error:UINT32_MAX;
        /* Failed reads may leave a previous page in the scratch buffer.
         * Decode failure can partially correct it. Never label either as
         * this operation's valid metadata. */
        if((!current&&(drain_gate==202u||drain_gate==204u))||
           (current&&(drain_gate==207u||f[6]==4u))){
            f[7]=ln_read_le32(raw);f[8]=ln_read_le32(raw+4);
            f[9]=raw[8]|((uint32_t)raw[9]<<8);
        }
        f[10]=lpn;
        if(!current){
            unsigned page=next?next-1u:0u,ce=page%4u;
            f[11]=d->layout.old_sequence;f[12]=d->original_group[ce]*128u+page/4u;f[13]=ce;
        }else if(ln_n58_wal_baseline_lookup(&NATIVE_WORK.baseline,lpn,&source)){
            f[11]=source.sequence;f[12]=source.row;f[13]=source.ce;
        }
        const uint8_t *a=0,*b=0;unsigned bytes=0;
        if(drain_gate==202u){a=d->controller.stage_io.raw;b=work.raw;bytes=work.hardware.physical_bytes;}
        if(drain_gate==207u){a=d->controller.current_page;b=d->controller.log_raw;bytes=4096u;}
        if(a){unsigned n=0;while(n<bytes&&a[n]==b[n])n++;f[14]=n;}
    }else if(phase==R_DRAIN_BUILD&&drain_gate>=300u){
        if(drain_gate>=304u){
            f[7]=d->controller.terminal.error;f[8]=d->controller.terminal.source.error;
            f[9]=d->controller.terminal.legacy.error;
        }
        if(drain_gate>=304u){f[10]=d->reference.bytes;f[11]=d->reference.fragments;}
        else {f[7]=d->layout.log_block;f[8]=NATIVE_WORK.baseline.sequence;f[9]=d->layout.log_sequence;}
        f[12]=work.region.scan.capacity;
        f[13]=work.region.scan.free_pages[0]|(work.region.scan.free_pages[1]<<8)|
            (work.region.scan.free_pages[2]<<16);f[14]=d->controller.log_pages;
    }else if(phase==R_DRAIN_SAVE&&drain_gate==400u){
        const struct ln_n58_drain_save *s=&d->save;
        f[7]=s->fault_operation;f[8]=s->fault_ce;f[9]=s->fault_row;
        f[10]=s->fault_program_result;f[11]=s->fault_read_result;f[12]=s->fault_pass;
        f[13]=s->fault_difference;
        f[14]=s->section|(s->member<<8)|(s->part<<16)|(s->fault_program_called?0x80000000u:0u);
    }
    ln_arm1176_barrier();f[0]=1u;
}

static void drain_controller_scan_begin(void){
    struct drain_controller_workspace *d=drain_workspace();
    d->reference=(struct ln_n58_drain_reference){0};
    for(unsigned n=0;n<3;n++)d->seen[n]=0;
    const struct ln_n58_recovery_root *root=&work.region.scan.latest;
    for(unsigned n=0;n<32;n++){
        d->reference.sha256[n]=work.init[464+n];
        d->reference.installation_id[n]=root->state.installation_id[n];
        d->reference.mount_nonce[n]=root->state.mount_nonce[n];
    }
    next=0;
    phase=R_DRAIN_PLAN_SCAN;
}

static void drain_close_remount(void){
    if(!ln_n58_volume_raw_source_close(&work.source)){unsafe=true;fail(7);return;}
    work.first.drain_closing=true;
    ln_n58_volume_begin();
    phase=R_LEGACY;
}

static void drain_plan_page(struct drain_controller_workspace *d){
    const struct ln_n58_recovery_root_scan *scan=&work.region.scan;
    unsigned member=next/scan->capacity;
    unsigned row=(scan->latest.state.apple_bytes+1535u)/1536u+next%scan->capacity;
    unsigned ce=scan->latest.state.anchor_bank[member];
    next++;
    if(!read_page(ce,row))return;
    if(ff(work.raw,work.hardware.physical_bytes))return;
    for(unsigned n=0;n<work.hardware.physical_bytes;n++)d->controller.stage_io.raw[n]=work.raw[n];
    if(ln_n58_boot_page_decode(work.raw,work.hardware.physical_bytes,true,work.logical)!=0||
       !equal(work.logical,"LNN4DPF1",8)||!equal(work.logical+32,d->reference.sha256,32))return;
    if(!read_page(ce,row))return;
    if(!equal(work.raw,d->controller.stage_io.raw,work.hardware.physical_bytes)){fail(9);return;}
    unsigned bytes=ln_read_le32(work.logical+28),parts=ln_read_le32(work.logical+24);
    if(!d->reference.bytes){d->reference.bytes=bytes;d->reference.fragments=parts;}
    unsigned index=ln_read_le32(work.logical+20),copied;
    if(!ln_n58_drain_frame_decode(&d->reference,work.logical,member,index,work.fragment,&copied)){
        fail(9);return;
    }
    uint64_t bit=(uint64_t)1u<<index;
    uint8_t *destination=d->wire+index*LN_N58_DRAIN_FRAGMENT_BYTES;
    if(member||(d->seen[member]&bit)){
        if(!(d->seen[0]&bit)||!equal(destination,work.fragment,copied)){fail(9);return;}
    }else{
        for(unsigned n=0;n<copied;n++)destination[n]=work.fragment[n];
    }
    d->seen[member]|=bit;
}

#ifdef LN_N58_RECOVERY_STARTUP
__attribute__((used,section(".native_recovery_update")))
static const uint32_t recovery_update_loader[]={0x344e4e4cu,0x314c5552u,1u,24u,1285u,0u};

static bool native_recovery_update_arrived(void){
    static const uint8_t own_build[32]=LINNET_BUILD_ID_BYTES;
    volatile uint32_t *mailbox=(volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+LN_N58_RECOVERY_UPDATE_OFFSET);
    bool arrived=mailbox[0]==LN_N58_RECOVERY_UPDATE_READY;
    mailbox[0]=0;
    recovery_update_bytes=mailbox[9];
    arrived&=recovery_update_bytes>=192u&&recovery_update_bytes<=LINNET_STAGE_CAPACITY;
    const volatile uint8_t *build=(const volatile uint8_t *)(mailbox+1);
    for(unsigned n=0;n<32u;n++)arrived&=build[n]==own_build[n];
    ln_arm1176_barrier();
    return arrived;
}

#endif

static bool drain_tail_reload(void){
    drain_gate=401u;
    if(source_epoch>=UINT32_MAX-2u||!ln_n58_volume_raw_source_close(&work.source))return false;
    source_epoch++;
    drain_gate=402u;
    if(!hardware())return false;
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    if(recovery_update_running){
        if(!apple_storage_requested)return false;
        struct ln_sha256 hash;
        ln_sha256_init(&hash);
        ln_sha256_update(&hash,drain_workspace()->save.root,4096u);
        ln_sha256_finish(&hash,recovery_update_drain_sha256);
        recovery_update_drain_pending=true;
    }
#endif
    next=found=0;
    phase=R_DISCOVER;
    return true;
}

/* Keep the entire last Apple checkpoint readable until the replacement
 * commits. Its referenced pages can span several control blocks. */
static unsigned drain_choose_control(const struct ln_n58_wal_baseline *base){
    if(base->entries[9]!=LN_N58_DRAIN_LEGACY_RECORDS-1u||
       base->size[9]!=base->entries[9]*4112u)return 0;
    unsigned excluded=0;
    int policy=ln_n58_initial_quarantine_control(&work.region.scan.latest,work.init,
        &NATIVE_WORK.pins,base,&excluded);
    if(policy<0)return 0;
    unsigned commit=ln_read_le32(base->wire+56)/512u,chosen=0;
    for(unsigned n=0;n<3u;n++){
        unsigned block=ln_read_le16(base->wire+72+2u*n);
        if(!block||block==commit||(policy==LN_N58_INITIAL_QUARANTINE_CONTROL&&block==excluded)||
           (chosen&&block>=chosen))continue;
        unsigned i=0;
        while(i<base->entries[9]&&ln_read_le32(base->section[9]+4112u*i+4106u)/512u!=block)i++;
        if(i==base->entries[9])chosen=block;
    }
    return chosen;
}

/* Derive the original recovery reservation from the pinned map and its
 * physical data tags. The live baseline describes the current reservation. */
static bool drain_capture_begin(struct drain_controller_workspace *d){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    const struct ln_n58_wal_baseline *base=&w->baseline;
    const struct ln_n58_journal_root *head=&work.region.scan.latest.state;
    const uint8_t *entry=work.map+128;
    unsigned ce=entry[8],row=ln_read_le32(entry);
    drain_gate=100u;
    if(ce>=4u||!read_page(ce,row))return false;
    unsigned parity=head->parity[ce];
    uint8_t *data=d->controller.old_page;
    drain_gate=101u;
    if(ln_n58_media_page_decode(work.raw,work.hardware.physical_bytes,parity,true,data)<0||
       (work.raw[9]!=0x40u&&work.raw[9]!=0x41u)||work.raw[8]!=255u)return false;
    uint32_t lpn=ln_read_le32(work.raw),logical=lpn/512u,first=logical*512u;
    drain_gate=102u;
    if(logical>=base->logical||first<head->media_first_page||
       first-head->media_first_page>head->media_pages||512u>head->media_pages-(first-head->media_first_page))
        return false;
    unsigned old=0,recovered=0;
    for(unsigned vb=1u;vb<base->usable;vb++){
        uint16_t physical;
        if(ln_n58_wal_baseline_physical(base,ce,vb,&physical)&&physical==row/128u){
            old=vb;recovered++;
        }
    }
    drain_gate=103u;
    if(recovered!=1u)return false;
    drain_gate=104u;
    for(unsigned bank=0;bank<4u;bank++)
        if(!ln_n58_wal_baseline_physical(base,bank,old,d->original_group+bank))return false;
    drain_gate=105u;
    if(!read_page(3u,d->original_group[3]*128u+127u)||
       ln_n58_media_page_decode(work.raw,work.hardware.physical_bytes,head->parity[3],true,data)<0||
       ln_read_le32(work.raw)!=first+511u||work.raw[8]!=255u||work.raw[9]!=0x41u)return false;
    drain_gate=106u;
    unsigned control=drain_choose_control(base);
    if(!control)return false;
    d->layout=(struct ln_n58_drain_legacy_layout){.control_block=control,
        .r_logical=logical,.old_block=old,.old_sequence=ln_read_le32(work.raw+4),
        .current_block=ln_read_le16(base->section[3]+6u*logical),.log_block=UINT32_MAX};
    /* The retained BASE identifies the committed checkpoint. Later dirty
     * metadata can already use commit_usn-1. Census every control page before
     * selecting a new sequence, including the nonreferenced dirty tail. */
    uint16_t controls[3];
    for(unsigned n=0;n<3u;n++)controls[n]=ln_read_le16(base->wire+72u+2u*n);
    ln_n58_ftl_control_begin(&d->control_census,base->usable,512u,controls,d->bundle);
    if(d->control_census.phase!=1u||d->control_census.error)return false;
    d->control_epoch=source_epoch;d->control_scanning=true;
    ln_sha256_init(&d->controller.recovery_hash);
    ln_sha256_init(&d->controller.current_hash);
    d->controller.log_pages=0;
    next=0;
    phase=R_DRAIN_BUILD;
    return true;
}

static bool drain_capture_control(struct drain_controller_workspace *d){
    const struct ln_n58_wal_baseline *base=&NATIVE_WORK.baseline;
    struct ln_n58_ftl_control *c=&d->control_census;
    if(!d->control_scanning||d->control_epoch!=source_epoch||next>1536u)return false;
    if(next==1536u){
        ln_n58_ftl_control_finish(c);
        if((c->phase!=2u&&c->phase!=3u)||c->error||!c->have_sequence||c->minimum<=1u||
           c->maximum-c->minimum>=0x7fffffffu||
           c->commit_usn!=ln_read_le32(base->wire+52)||c->commit_page!=ln_read_le32(base->wire+56)||
           !equal(c->context,base->section[0],4096u))return false;
        d->layout.control_usn=c->minimum-1u;d->control_scanning=false;
        next=0;return true;
    }
    unsigned page=next%512u,vb=c->controls[next/512u],ce=page%4u;
    uint16_t physical;
    if(!ln_n58_wal_baseline_physical(base,ce,vb,&physical))return false;
    unsigned row=physical*128u+page/4u,bytes=work.hardware.physical_bytes;
    if(!read_page(ce,row))return false;
    for(unsigned n=0;n<bytes;n++)d->controller.stage_io.raw[n]=work.raw[n];
    if(!read_page(ce,row)||!equal(work.raw,d->controller.stage_io.raw,bytes))return false;
    bool blank=ff(work.raw,bytes);
    if(!blank&&ln_n58_media_page_decode(work.raw,bytes,work.region.scan.latest.state.parity[ce],true,
           d->controller.old_page)<0)return false;
    ln_n58_ftl_control_page(c,vb*512u+page,blank?0:1,blank?0:work.raw,
        blank?0:d->controller.old_page);
    if(c->error)return false;
    next++;return true;
}

static bool drain_capture_page(struct drain_controller_workspace *d){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    struct ln_n58_drain_legacy_layout *layout=&d->layout;
    const struct ln_n58_journal_root *r=&work.region.scan.latest.state;
    unsigned page=next++,ce=page%4u,row=d->original_group[ce]*128u+page/4u;
    uint32_t lpn=layout->r_logical*512u+page;
    struct ln_n58_drain_controller_work *c=&d->controller;
    unsigned bytes=work.hardware.physical_bytes;
    drain_gate=200u;if(!read_page(ce,row))return false;
    for(unsigned n=0;n<bytes;n++)c->stage_io.raw[n]=work.raw[n];
    drain_gate=201u;if(!read_page(ce,row))return false;
    drain_gate=202u;if(!equal(work.raw,c->stage_io.raw,bytes))return false;
    drain_gate=203u;if(ln_n58_media_page_decode(work.raw,bytes,r->parity[ce],true,c->old_page)<0)return false;
    drain_gate=204u;if(ln_read_le32(work.raw)!=lpn||!ln_read_le32(work.raw+4)||
       ln_read_le32(work.raw+4)>layout->old_sequence||work.raw[8]!=255u||
       (work.raw[9]!=0x40u&&work.raw[9]!=0x41u))return false;
    unsigned media=lpn-r->media_first_page;
    drain_gate=205u;if(!ln_n58_wal_data_read4096(&w->data,source_epoch,media,c->current_page))return false;
    drain_gate=206u;if(!ln_n58_wal_data_read4096(&w->data,source_epoch,media,c->log_raw))return false;
    drain_gate=207u;if(!equal(c->current_page,c->log_raw,4096))return false;
    if(!equal(c->old_page,c->current_page,4096)){
        layout->difference[page>>3]|=(uint8_t)(1u<<(page&7u));
        c->log_pages++;
    }
    ln_sha256_update(&c->recovery_hash,c->old_page,4096);
    ln_sha256_update(&c->current_hash,c->current_page,4096);
    return true;
}

static unsigned drain_choose_log(const struct ln_n58_wal_baseline *base,
    const struct drain_controller_workspace *d){
    for(unsigned n=0;n<base->free_count;n++){
        unsigned block=ln_read_le16(base->section[7]+2u*n);
        if(block==d->layout.old_block||block==d->layout.current_block)continue;
        bool admitted=true;
        for(unsigned j=0;j<ln_read_le32(work.init+60);j++){
            const uint8_t *entry=work.init+512u+8u*j;
            if(entry[5]==LN_N58_CONTEXT_METADATA&&ln_read_le16(entry+2)==block)admitted=false;
        }
        for(unsigned ce=0;ce<4u&&admitted;ce++){
            uint16_t physical;
            admitted=ln_n58_wal_baseline_physical(base,ce,block,&physical)&&physical&&
                !ln_n58_recovery_pins_protected(&NATIVE_WORK.pins,ce,physical*128u);
        }
        if(admitted)return block;
    }
    return 0;
}

static bool drain_capture_finish(struct drain_controller_workspace *d){
    struct ln_n58_wal_mount_work *w=&NATIVE_WORK;
    struct ln_n58_drain_controller_work *c=&d->controller;
    const struct ln_n58_wal_baseline *base=&w->baseline;
    unsigned map_bytes=work.reference.bytes;
    ln_sha256_finish(&c->recovery_hash,d->layout.old_sha256);
    ln_sha256_finish(&c->current_hash,d->layout.current_sha256);
    if(c->log_pages){
        drain_gate=300u;
        d->layout.log_block=drain_choose_log(base,d);
        d->layout.log_sequence=base->sequence+1u;
        if(!d->layout.log_block||d->layout.log_sequence<=base->sequence)return false;
    }
    drain_gate=301u;if(!ln_n58_wal_mount_active_root_repair(&work.native,source_epoch))return false;
    drain_gate=302u;if(!ln_n58_recovery_root_encode(&work.region.scan.latest,d->bundle,d->save.projection))return false;
    drain_gate=303u;if(12288u+map_bytes+base->bytes>sizeof(d->bundle))return false;
    uint8_t *out=d->bundle+4096;
    const uint8_t *pieces[]={work.init,work.map,w->heads.lease_wire,base->wire};
    const unsigned bytes[]={4096u,map_bytes,4096u,base->bytes};
    for(unsigned j=0;j<4u;j++)for(unsigned n=0;n<bytes[j];n++)*out++=pieces[j][n];
    c->terminal.error=c->terminal.source.error=c->terminal.legacy.error=0;
    d->reference.bytes=d->reference.fragments=0;
    drain_gate=304u;
    if(!ln_n58_drain_terminal2_pack(d->bundle,base->bytes,map_bytes,&d->layout,d->wire,&d->reference,
           d->pack_table,c->expanded,&c->terminal,&c->view,c->records,c->context))return false;
    drain_gate=305u;if(!ln_n58_drain_root_genesis(&c->view,c->context,&d->root,d->save.root))return false;

    drain_slots=d->reference.fragments+LN_N58_DRAIN_SAVE_OVERHEAD;
    drain_gate=306u;if(drain_slots>work.region.scan.capacity)return false;
    for(unsigned n=0;n<3u;n++)if(work.region.scan.free_pages[n]<drain_slots){
        work.first.root_gc_checked=false;
        phase=R_READY;
        return true;
    }
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    /* DRAIN's append attempts and the next CLOSED collection protect
     * different records. Reserve both before the first ownership change. */
    if(!closed_gc_capable())return false;
    if(!closed_gc_drain_budget(&work.region.scan,drain_slots)){
        work.first.root_gc_checked=false;phase=R_READY;return true;
    }
#endif
    /* Check the exact plan that cold Recovery would consume before changing
     * storage ownership. The expanded source bundle is no longer needed. */
    for(unsigned n=0;n<4096u;n++)d->bundle[n]=c->context[n];
    drain_gate=307u;if(!ln_n58_drain_controller_prepare(&d->reference,d->wire,&d->root.genesis,d->bundle,c))return false;
    drain_gate=308u;
    if(!ln_n58_volume_raw_drain_save_begin(&work.source,&work.native,&work.region.scan,
           &d->save,c,&d->reference,d->wire))return false;
    phase=R_DRAIN_SAVE;
    return true;
}

static void drain_shutdown_poll(void){
    drain_gate=10u;
    /* Interrupted boot-attempt repair owns its intermediate media lease. */
    if(work.first.reset_requested&&!work.first.reset_verified)return;
    if(phase==R_MEDIA_READY){
        if(NATIVE_WORK.data.committed||NATIVE_WORK.baseline.logs||
           work.first.publication.head_generation||!media_recover()){
            if(work.source.unsafe_latched)unsafe=true;
            fail(9);
        }else work.first.media_requested=work.first.media_resume=false;
        return;
    }
    /* A fresh remount reaches READY one outer-loop iteration before
     * write_poll resumes its retained media request. That continuation owns
     * this boundary; do not submit another request or begin stock capture. */
    if(phase!=R_READY||work.first.media_resume||!work.first.root_gc_checked||!work.first.reset_checked||
       work.region.scan.latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE)return;
    if(work.region.scan.latest.state.boot.attempt_pending)return;
    if(NATIVE_WORK.data.committed||NATIVE_WORK.baseline.logs||NATIVE_WORK.heads.selected.generation){
        if(!ln_n58_recovery_media_prepare()&&phase!=R_FAILED)fail(9);
        return;
    }
    if(!native_namespace(LN_N58_RECOVERY_NATIVE_ACTIVE,false)||
       !ln_n58_wal_mount_active_root_repair(&work.native,source_epoch)||
       !drain_capture_begin(drain_workspace()))fail(9);
}

static bool drain_controller_poll(void){
    struct drain_controller_workspace *d=drain_workspace();
    if(phase==R_DRAIN_BUILD){
        if(d->control_scanning){if(!drain_capture_control(d))fail(9);return true;}
        if(!(next<512u?drain_capture_page(d):drain_capture_finish(d)))fail(9);
        return true;
    }
    if(phase==R_DRAIN_SAVE){
        drain_gate=400u;
        bool complete;
        if(!ln_n58_volume_raw_drain_save_poll(&d->save,&complete)||(complete&&!drain_tail_reload())){
            if(work.source.unsafe_latched||!ln_n58_nand_dma_idle())unsafe=true;
            fail(9);
        }
        return true;
    }
    if(phase==R_DRAIN_PLAN_SCAN){
        drain_gate=500u;
        if(next<3u*work.region.scan.capacity){drain_plan_page(d);return true;}
        if(!d->reference.bytes){
            /* A remap-only image must reconstruct the enrolled source map
             * and pins from the plan before admitting a materialized close. */
            struct ln_n58_initial_quarantine_target target;
            int enrollment=ln_n58_initial_quarantine_candidate(&work.region.scan.latest,&target);
            if(enrollment<0||(enrollment&&LN_N58_INITIAL_QUARANTINE_REQUIRED==LN_N58_INITIAL_QUARANTINE_REMAPPED)||
               work.region.scan.latest_pristine_mask!=7u)fail(9);
            else drain_close_remount();
            return true;
        }
        uint64_t all=((uint64_t)1u<<d->reference.fragments)-1u;
        for(unsigned n=0;n<3;n++)if(d->seen[n]!=all){fail(9);return true;}
        if(!ln_n58_drain_controller_prepare(&d->reference,d->wire,&work.region.scan.latest,
                work.init,&d->controller)){
            struct ln_n58_initial_quarantine_target target;
            /* An enrolled refusal must not become the materialized-stock
             * fallback: a recovered plan may name the excluded control. */
            if(ln_n58_initial_quarantine_candidate(&work.region.scan.latest,&target)!=0){
                fail(9);return true;
            }
            /* Recovery can still close an independently verified stock
             * mapping that has already been materialized. */
            if(work.region.scan.latest_pristine_mask!=7u)fail(9);
            else drain_close_remount();
            return true;
        }
        if(work.region.scan.latest_pristine_mask!=7u){
            if(!ln_n58_recovery_root_encode(&work.region.scan.latest,d->save.root,d->save.projection)||
               !ln_n58_volume_raw_drain_save_begin(&work.source,0,&work.region.scan,
                   &d->save,&d->controller,&d->reference,d->wire))fail(9);
            else phase=R_DRAIN_SAVE;
            return true;
        }
        if(!ln_n58_volume_raw_drain_controller_begin(&work.source,&d->controller)){fail(9);return true;}
        phase=R_DRAIN_CONTROLLER;
        return true;
    }
    if(phase!=R_DRAIN_CONTROLLER)return false;
    drain_gate=600u;
    bool finished;
    if(!ln_n58_volume_raw_drain_controller_poll(&d->controller,ln_time_us(),&finished)){
        if(work.source.unsafe_latched||!ln_n58_nand_dma_idle())unsafe=true;
        fail(9);
    }else if(finished)drain_close_remount();
    return true;
}
