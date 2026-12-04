/* Native CLOSED -> INITIAL namespace owner. Included by nand_volume.c so the
 * already qualified Boot-BCH backend remains private. No caller can provide
 * physical addresses, frames, completion events or a replacement INIT. */
#ifdef N58_CAPTURE_AUDIT
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
#include "journal_plan.h"
#endif
#define NS namespace_open
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
static bool ns_open_budget(void){
    unsigned k=NS.maps.reference.fragments;
    if(!k||!ln_n58_context_capacity(NS.region.scan.capacity,1u,k))return false;
    uint32_t free[3];
    for(unsigned member=0;member<3;member++){
        unsigned pristine=0;
        for(unsigned n=0;n<k;n++)pristine+=(NS.maps.pristine[member]>>n)&1u;
        unsigned reserve=2u*(k-pristine+3u);
        if(NS.region.scan.free_pages[member]<reserve)return false;
        free[member]=NS.region.scan.free_pages[member]-reserve;
    }
    struct ln_n58_journal_plan plan;
    return ln_n58_journal_plan_map(NS.region.scan.capacity,free,NS.region.scan.latest.state.generation,
        1u,k+3u,0,true,&plan);
}
#endif
void ln_n58_volume_namespace_status(uint32_t out[14]){
    if(((uintptr_t)out&3u)||!source_destination(out,14u*sizeof(*out)))return;
    const uint32_t v[]={NS.phase,NS.error,NS.stage,NS.next,NS.scan_epoch,
        NS.region.scan.capacity,NS.region.scan.free_pages[0],NS.region.scan.free_pages[1],
        NS.region.scan.free_pages[2],NS.map_writer.error,NS.context_writer.error,
        NS.root_writer.error,boot_program_unsafe,boot_program_failed};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
static void ns_hash(const uint8_t *p,unsigned bytes,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,out);
}
static bool ns_fail(unsigned why){
    NS.error=why;NS.phase=4;boot_program_failed=true;boot_program_mask=0;return false;
}
static bool ns_scan_begin(void){
    if(NS.scan_epoch>=UINT32_MAX-1u)return ns_fail(1);
    NS.scan_epoch++;NS.next=0;NS.sequence=0;
    if(!ln_n58_recovery_region_begin(&NS.region,&NS.desired,NS.scan_epoch,NS.projection)||
       !ln_n58_recovery_scan_begin(&NS.maps,&capture_audit.policy,&capture_audit.reference,
            NS.region.scan.capacity,NS.scan_epoch,NS.scanned_map,sizeof(NS.scanned_map))||
       !ln_n58_context_scan_begin(&NS.context,&NS.policy,NS.init_sha256,
            NS.region.scan.capacity,NS.scan_epoch,NS.scanned_init,4096))return ns_fail(2);
    NS.phase=1;return true;
}
bool ln_n58_volume_namespace_begin(uint32_t epoch,const void *owner){
    if(NS.started||!ln_n58_volume_capture_complete(epoch,owner)||boot_program_owner||
       boot_program_unsafe||boot_program_failed||capture_audit.scan_epoch>=UINT32_MAX-5u)return false;
    const struct ln_n58_recovery_root_scan *h=capture_audit.head;
    if(!ln_n58_recovery_root_scan_closed(h,capture_audit.scan_epoch)||
       !same(h->latest_digest,capture_audit.root_sha256,32)||h->latest.state.generation>=UINT64_MAX-1u)return false;
    uint8_t ids[64];if(!ln_n58_volume_boot_admit(epoch,ids))return false;
    for(unsigned ce=0;ce<4;ce++)if(!same(ids+16u*ce+4,h->latest.state.chip_id[ce],12))return false;
    copy(NS.map,capture_audit.map,capture_audit.reference.bytes);copy(NS.init,capture_audit.original_init,4096);
    ns_hash(NS.init,4096,NS.init_sha256);NS.desired=h->latest;
    NS.desired.state.generation++;NS.desired.state.mount_generation=NS.desired.state.generation;
    NS.desired.state.flags=LN_N58_JOURNAL_ROOT_OPEN;NS.desired.native_ownership=LN_N58_RECOVERY_NATIVE_INITIAL;
    NS.desired.map_schema=1;NS.desired.map=capture_audit.reference;
    NS.desired.state.control_usn=get32(NS.init+52);
    NS.desired.state.data_sequence=get32(NS.init+56);
    for(unsigned n=0;n<3;n++)NS.desired.state.controls[n]=get16(NS.init+64+2u*n);
    copy((uint8_t *)NS.desired.state.vfl_sha256,NS.init+208,128);
    static const uint8_t domain[8]={'L','N','N','4','O','P','I','1'};
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);
    ln_sha256_update(&hash,capture_audit.root_sha256,32);ln_sha256_update(&hash,capture_audit.reference.sha256,32);
    ln_sha256_update(&hash,NS.init_sha256,32);ln_sha256_finish(&hash,NS.claim);
    for(unsigned n=0;n<32;n++){
        NS.desired.state.mount_nonce[n]=capture_audit.policy.mount_nonce[n];
        NS.desired.state.previous_sha256[n]=capture_audit.root_sha256[n];
        NS.desired.state.context_sha256[n]=NS.init_sha256[n];
        NS.desired.state.operation_id[n]=NS.desired.state.semantic_id[n]=NS.claim[n];
    }
    if(!ln_n58_recovery_root_encode(&NS.desired,NS.wire,NS.projection)||
       !ln_n58_context_policy_from_root(&NS.desired,&NS.policy))return false;
    ns_hash(NS.wire,4096,NS.digest);NS.epoch=epoch;NS.scan_epoch=capture_audit.scan_epoch;NS.started=true;
    boot_program_owner=owner;boot_program_epoch=epoch;boot_program_mask=14u;boot_program_role=BOOT_OWNER_OPEN;
    return ns_scan_begin();
}
static bool ns_read(unsigned ce,unsigned row){
    if(!ln_n58_volume_boot_idle(NS.epoch,capture_audit.owner))return ns_fail(3);
    if(ln_n58_nand_raw_window(ce,row,volume.raw)!=1||!ln_n58_nand_dma_idle()){
        boot_program_uncertain(80);return ns_fail(3);
    }
    copy(NS.raw,volume.raw,4352);
    if(ln_n58_nand_raw_window(ce,row,volume.raw)!=1||!ln_n58_nand_dma_idle()){
        boot_program_uncertain(80);return ns_fail(3);
    }
    return same(NS.raw,volume.raw,4096u+spare)||ns_fail(4);
}
static bool ns_scan_poll(void){
    if(NS.next<512u){
        unsigned role=NS.next/128u,row=NS.next%128u;
        unsigned ce=role?NS.desired.state.anchor_bank[role-1u]:NS.desired.state.primary_bank;
        if(!ns_read(ce,row))return false;
        /* Region decoding can correct owned raw RAM. Classify the independent
         * replica inventories first so a corrected frame never becomes pristine. */
        unsigned first=(NS.desired.state.apple_bytes+1535u)/1536u;
        if(role&&row>=first){
            bool blank=erased(NS.raw,4096u+spare);
            int bits=blank?-1:ln_n58_boot_page_decode(NS.raw,4096u+spare,true,NS.frame);
            enum ln_n58_recovery_page status=blank?LN_N58_RECOVERY_RAW_FF:bits<0?LN_N58_RECOVERY_OTHER:
                bits?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
            if(!ln_n58_recovery_scan_page(&NS.maps,NS.scan_epoch,role-1u,row-first,status,NS.frame,NS.fragment)||
               !ln_n58_context_scan_page(&NS.context,NS.scan_epoch,role-1u,row-first,status,NS.frame,NS.fragment))return ns_fail(5);
            /* Preserve physical correction evidence for the region scan. */
            copy(NS.raw,volume.raw,4352);
        }
        if(!ln_n58_recovery_region_page(&NS.region,NS.scan_epoch,role,row,LN_N58_REGION_READ,
                NS.raw,NS.frame,NS.projection))return ns_fail(6);
        NS.next++;return true;
    }
    bool maps=ln_n58_recovery_scan_finish(&NS.maps,NS.scan_epoch);
    bool context=ln_n58_context_scan_finish(&NS.context,NS.scan_epoch);
    if(!ln_n58_recovery_region_finish(&NS.region,NS.scan_epoch)||NS.region.prefix_good!=15u||
       NS.region.prefix_bad||NS.region.unreadable||NS.region.primary_tail_bad||
       NS.region.scan.latest_mask!=7u||NS.region.scan.latest_pristine_mask!=7u||
       NS.maps.unreadable_mask||NS.context.unreadable_mask||
       (!maps&&NS.maps.error!=LN_N58_RECOVERY_SCAN_MISSING)||
       (!context&&NS.context.error!=LN_N58_RECOVERY_SCAN_MISSING))return ns_fail(7);
    for(unsigned ce=0;ce<4;ce++)if(NS.region.prefix_corrected[ce])return ns_fail(7);
    for(unsigned m=0;m<3;m++)if(NS.maps.high_water[m]!=NS.region.scan.high_water[m]||
        NS.context.high_water[m]!=NS.region.scan.high_water[m])return ns_fail(8);
    if(NS.stage<3u){
        if(!ln_n58_recovery_root_scan_closed(&NS.region.scan,NS.scan_epoch)||
           !same(NS.region.scan.latest_digest,capture_audit.root_sha256,32))return ns_fail(9);
    }else{
        if(!same(NS.region.scan.latest_digest,NS.digest,32)||
           !ln_n58_recovery_scan_matches(&NS.maps,&NS.region.scan,&NS.desired,7u)||
           !ln_n58_context_scan_matches(&NS.context,&NS.region.scan,&NS.desired,7u))return ns_fail(10);
        boot_program_owner=0;boot_program_mask=0;boot_program_role=BOOT_OWNER_NONE;
        NS.complete=true;NS.phase=3;return true;
    }
    bool begun=false;
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    if(NS.stage==0u&&!ns_open_budget()){
        if(!NS.maps.reference.fragments||NS.region.scan.latest.state.generation>UINT64_MAX-8u||
           !ln_n58_context_capacity(NS.region.scan.capacity,1u,NS.maps.reference.fragments))return ns_fail(11);
        /* No publisher or physical mutation has begun. Retain the complete
         * inventory, including matching pristine parts, for the owner. */
        NS.phase=5u;return true;
    }
#endif
    if(NS.stage==0u)begun=ln_n58_recovery_map_publish_begin(&NS.map_writer,&NS.region.scan,&NS.maps,
        NS.map,capture_audit.reference.bytes,NS.claim,1u,&NS.writer.map);
    if(NS.stage==1u||NS.stage==2u){
        uint8_t evidence[1024];
        if(!ln_n58_volume_evidence(NS.epoch,evidence))return ns_fail(20);
        if(NS.stage==1u)begun=ln_n58_context_publish_open_begin(&NS.context_writer,&NS.region.scan,&NS.maps,
            &NS.context,NS.init,NS.claim,1u,&NS.writer.context,evidence);
        else begun=ln_n58_recovery_root_publish_open_begin(&NS.root_writer,&NS.region.scan,NS.wire,
            NS.claim,1u,&NS.maps,&NS.context,&NS.writer.root,evidence);
    }
    if(!begun)return ns_fail(11u+NS.stage);
    NS.phase=2;NS.sequence=0;return true;
}
static bool ns_publish_poll(void){
    struct ln_n58_root_action action;bool valid=false;
    if(NS.stage==0u)valid=ln_n58_recovery_map_publish_action(&NS.map_writer,&action);
    if(NS.stage==1u)valid=ln_n58_context_publish_action(&NS.context_writer,&action);
    if(NS.stage==2u)valid=ln_n58_recovery_root_publish_action(&NS.root_writer,&action);
    if(!valid)return ns_fail(14);
    if(action.kind==LN_N58_ROOT_ACTION_DONE){NS.stage++;return ns_scan_begin();}
    if(action.sequence<=NS.sequence||action.member>3u||action.physical_bytes!=4096u+spare)return ns_fail(15);
    NS.sequence=action.sequence; /* Consume before executing an action. */
    struct ln_n58_root_event event={.sequence=action.sequence,.member=action.member,.ordinal=action.ordinal,
        .physical_bytes=action.physical_bytes};copy(event.claim,action.claim,32);
    if(action.kind==LN_N58_ROOT_ACTION_IDLE){event.status=LN_N58_ROOT_OBS_IDLE;}
    else{
        if(action.member>=3u||action.ordinal>=NS.region.scan.capacity)return ns_fail(15);
        unsigned ce=NS.desired.state.anchor_bank[action.member];
        unsigned row=(NS.desired.state.apple_bytes+1535u)/1536u+action.ordinal;
        if(action.kind==LN_N58_ROOT_ACTION_PROGRAM){
            const uint8_t *frame=NS.stage==0u?NS.writer.map.frame:NS.stage==1u?NS.writer.context.frame:NS.writer.root.frame;
            const uint8_t *raw=NS.stage==0u?NS.writer.map.raw:NS.stage==1u?NS.writer.context.raw:NS.writer.root.raw;
            uint8_t digest[32];ns_hash(raw,action.physical_bytes,digest);
            if(!same(digest,action.physical_sha256,32))return ns_fail(16);
            uint32_t result=boot_program_frame(NS.epoch,capture_audit.owner,ce,row,frame,1536);
            if(result!=1u)return ns_fail(17);
            event.status=LN_N58_ROOT_OBS_PROGRAM;
        }else if(action.kind==LN_N58_ROOT_ACTION_EMPTY||action.kind==LN_N58_ROOT_ACTION_COPY||
                 action.kind==LN_N58_ROOT_ACTION_VERIFY){
            if(!ns_read(ce,row))return false;
            ns_hash(NS.raw,action.physical_bytes,event.physical_sha256);
            event.status=action.kind==LN_N58_ROOT_ACTION_EMPTY?LN_N58_ROOT_OBS_RAW_FF:LN_N58_ROOT_OBS_READ;
        }else return ns_fail(18);
    }
    bool observed=false;
    if(NS.stage==0u)observed=ln_n58_recovery_map_publish_observe(&NS.map_writer,&event);
    if(NS.stage==1u)observed=ln_n58_context_publish_observe(&NS.context_writer,&event);
    if(NS.stage==2u)observed=ln_n58_recovery_root_publish_observe(&NS.root_writer,&event);
    return observed||ns_fail(19);
}
bool ln_n58_volume_namespace_poll(uint32_t epoch,const void *owner){
    if(!NS.started||NS.complete||NS.phase==4u||epoch!=NS.epoch||owner!=capture_audit.owner||
       boot_program_role!=BOOT_OWNER_OPEN||!ln_n58_volume_boot_idle(epoch,owner))return false;
    if(!ln_n58_volume_capture_complete(epoch,owner)||
       !ln_n58_recovery_map_validate(&capture_audit.policy,NS.map,capture_audit.reference.bytes,
            capture_audit.reference.sha256)||!same(NS.init,capture_audit.original_init,4096))return ns_fail(20);
    if(NS.phase==1u)return ns_scan_poll();
    if(NS.phase==2u)return ns_publish_poll();
    return ns_fail(21);
}
bool ln_n58_volume_namespace_complete(uint32_t epoch,const void *owner,uint32_t *scan_epoch){
    if(!NS.complete||NS.phase!=3u||NS.error||epoch!=NS.epoch||owner!=capture_audit.owner||
       !source_destination(scan_epoch,sizeof(*scan_epoch))||boot_program_owner||boot_program_unsafe||
       boot_program_failed||!ln_n58_volume_capture_complete(epoch,owner))return false;
    *scan_epoch=NS.scan_epoch;return true;
}
bool ln_n58_volume_namespace_space_shortage(uint32_t epoch,const void *owner){
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    return NS.started&&!NS.complete&&!NS.error&&NS.phase==5u&&!NS.stage&&!NS.sequence&&
        !NS.map_writer.active&&!NS.context_writer.active&&!NS.root_writer.active&&
        epoch==NS.epoch&&owner==capture_audit.owner&&boot_program_role==BOOT_OWNER_OPEN&&
        ln_n58_volume_boot_idle(epoch,owner)&&ln_n58_volume_capture_complete(epoch,owner);
#else
    (void)epoch;(void)owner;return false;
#endif
}
bool ln_n58_volume_namespace_release_for_gc(uint32_t epoch,const void *owner,uint32_t *scan_epoch){
#ifdef LINNET_N58_CLOSED_GC_CANDIDATE
    if(!source_destination(scan_epoch,sizeof(*scan_epoch))||NS.scan_epoch>=UINT32_MAX-2u||
       !ln_n58_volume_namespace_space_shortage(epoch,owner)||!capture_release_ready(epoch,owner))return false;
    uint32_t observed=NS.scan_epoch;
    /* All fallible checks precede this owner retirement. No controller call
     * or second evidence check can leave a half-released namespace claim. */
    NS=(__typeof__(NS)){0};boot_program_owner=0;boot_program_epoch=0;boot_program_mask=0;boot_program_role=BOOT_OWNER_NONE;
    capture_audit=(__typeof__(capture_audit)){0};
    *scan_epoch=observed;return true;
#else
    (void)epoch;(void)owner;(void)scan_epoch;return false;
#endif
}
#undef NS
#else
void ln_n58_volume_namespace_status(uint32_t out[14]){
    /* The read-only loader has no namespace owner or audit writer helper. */
    if(!out||((uintptr_t)out&3u)||(uintptr_t)out>UINTPTR_MAX-14u*sizeof(*out))return;
    for(unsigned n=0;n<14;n++)out[n]=0;
}
bool ln_n58_volume_namespace_begin(uint32_t epoch,const void *owner){(void)epoch;(void)owner;return false;}
bool ln_n58_volume_namespace_poll(uint32_t epoch,const void *owner){(void)epoch;(void)owner;return false;}
bool ln_n58_volume_namespace_complete(uint32_t epoch,const void *owner,uint32_t *scan_epoch){
    (void)epoch;(void)owner;(void)scan_epoch;return false;
}
bool ln_n58_volume_namespace_space_shortage(uint32_t epoch,const void *owner){(void)epoch;(void)owner;return false;}
bool ln_n58_volume_namespace_release_for_gc(uint32_t epoch,const void *owner,uint32_t *scan_epoch){(void)epoch;(void)owner;(void)scan_epoch;return false;}
#endif
