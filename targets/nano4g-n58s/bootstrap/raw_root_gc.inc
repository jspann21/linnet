/* Private Root4 collection publication owner; included by volume_raw_source.c.
 * Reconstruction uses a separate scoped writer and a fresh source lifetime. */
#define GC native_gc
static bool gc_fail(unsigned error){GC.error=error;GC.active=false;GC.phase=6;owner.write_failed=true;return false;}
static const struct ln_n58_recovery_root_scan *gc_head(void){
    return GC.closed?&GC.closed->region->scan:GC.mount->root;
}
static unsigned gc_mask(void){
    const struct ln_n58_recovery_root_scan *h=gc_head();
    return GC.operation==LN_N58_NATIVE_ROOT_GC_CLOSE||h->latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT?7u:
        7u&~(1u<<h->latest.state.victim);
}
static bool gc_current(struct ln_n58_wal_mount *m){
    if(GC.closed){
        const struct ln_n58_recovery_root_scan *h=gc_head();
        unsigned mask=h->latest_pristine_mask;
        if(h->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT)mask&=gc_mask();
        unsigned prefixes=h->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT?1u|(gc_mask()<<1):15u;
        return !m&&owner.active&&!owner.unsafe&&!owner.writer&&!owner.write_failed&&!activation.active&&
            owner.source==GC.closed->source&&owner.epoch==GC.epoch&&owner.write_epoch==GC.epoch&&
            owner.source->read==read&&owner.source->context==(void *)(uintptr_t)GC.epoch&&
            !owner.source->active&&!owner.source->unsafe_latched&&ln_n58_nand_dma_idle()&&
            equal(h->latest_digest,GC.parent,32)&&
            ln_n58_closed_root_current(GC.closed,mask,prefixes,&GC.closed_proof);
    }
    if(!(m&&m==GC.mount&&owner.active&&!owner.unsafe&&!owner.writer&&!owner.write_failed&&
        !activation.active&&owner.source==m->source&&owner.epoch==GC.epoch&&m->epoch==GC.epoch&&
        owner.write_epoch==GC.epoch&&!owner.source->active&&!owner.source->unsafe_latched&&ln_n58_nand_dma_idle()&&
        equal(m->root_sha256,GC.parent,32)&&equal(m->root->latest_digest,GC.parent,32)&&
        m->ready&&m->complete&&!m->active&&!m->error&&!m->unsafe_latched&&
        m->root->complete&&!m->root->active&&!m->root->error&&!m->root->unsafe_latched))return false;
    uint8_t sha[32];hash(&m->root->latest,sizeof(m->root->latest),sha);
    return equal(sha,GC.parent_fields,32);
}
/* Full retained WAL/BASE/HEAD/DATA proof at admission and each semantic barrier.
 * Inventory polls hold all these bytes exclusively; rehashing the entire
 * baseline on every read would make bounded boot maintenance needlessly slow. */
static bool gc_mount_proof(void){
    if(GC.closed){
        unsigned mask=gc_head()->latest_pristine_mask;
        if(gc_head()->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT)mask&=gc_mask();
        return ln_n58_closed_root_current(GC.closed,mask,
            gc_head()->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT?1u|(gc_mask()<<1):15u,&GC.closed_proof);
    }
    return GC.operation==LN_N58_NATIVE_ROOT_GC_INTENT?
        ln_n58_wal_mount_active_root_repair(GC.mount,GC.epoch):
        ln_n58_wal_mount_root_gc_recovery(GC.mount,GC.epoch);
}
static bool gc_scan_begin(bool verify){
    struct ln_n58_context_policy policy;
    GC.next=0;GC.lineage_mask=0;GC.scan_epoch=GC.epoch+(verify?1u:0u);
    if(GC.closed){
        if(!ln_n58_recovery_region_begin(&GC.region,&gc_head()->latest,GC.scan_epoch,GC.projection))return gc_fail(1);
        GC.phase=verify?4u:1u;return true;
    }
    if(!ln_n58_context_policy_from_root(&GC.mount->root->latest,&policy)||
       !ln_n58_recovery_region_begin(&GC.region,&GC.mount->root->latest,GC.scan_epoch,GC.projection)||
       !ln_n58_recovery_scan_begin(&GC.maps,&policy.recovery,&GC.mount->root->latest.map,
            GC.region.scan.capacity,GC.scan_epoch,GC.map,sizeof(GC.map))||
       !ln_n58_context_scan_begin(&GC.context,&policy,GC.mount->root->latest.state.context_sha256,
            GC.region.scan.capacity,GC.scan_epoch,GC.init,4096))return gc_fail(1);
    GC.phase=verify?4u:1u;return true;
}
bool ln_n58_volume_raw_root_gc_begin(struct ln_n58_wal_mount *m,const struct ln_n58_recovery_installation *i,
    const struct ln_n58_recovery_region *r,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,unsigned operation){
    const void *p[]={m,i,r,maps,context};const unsigned sizes[]={sizeof(*m),sizeof(*i),sizeof(*r),sizeof(*maps),sizeof(*context)};
    for(unsigned j=0;j<5;j++)if(!separate(p[j],sizes[j],&GC,sizeof(GC))||!separate(p[j],sizes[j],&owner,sizeof(owner)))return false;
    if(operation<LN_N58_NATIVE_ROOT_GC_INTENT||operation>LN_N58_NATIVE_ROOT_GC_CLOSE||
       !span(m->source,sizeof(*m->source))||!span(m->work,sizeof(*m->work))||!span(m->root,sizeof(*m->root))||
       !separate(m->source,sizeof(*m->source),&GC,sizeof(GC))||!separate(m->work,sizeof(*m->work),&GC,sizeof(GC))||
       !separate(m->root,sizeof(*m->root),&GC,sizeof(GC))||!separate(m->init,4096,&GC,sizeof(GC))||
       !separate(m->map,m->map_bytes,&GC,sizeof(GC))||m->root!=&r->scan||m->map!=maps->table||m->init!=context->table||
       !owner.active||owner.unsafe||owner.writer||owner.write_failed||activation.active||GC.active||rebind_owner||
       owner.source!=m->source||owner.epoch!=m->epoch||owner.epoch>=UINT32_MAX-2u||
       owner.write_epoch>=owner.epoch||GC.epoch>=owner.epoch||m->source->active||m->source->unsafe_latched||
       !ln_n58_nand_dma_idle()||!ln_n58_recovery_installation_matches(i,&m->root->latest))return false;
    if(operation==LN_N58_NATIVE_ROOT_GC_INTENT?!ln_n58_wal_mount_active_root_repair(m,m->epoch):
        !ln_n58_wal_mount_root_gc_recovery(m,m->epoch))return false;
    GC=(__typeof__(GC)){0};GC.mount=m;GC.installation=i;GC.epoch=m->epoch;GC.operation=operation;
    hash(&m->root->latest,sizeof(m->root->latest),GC.parent_fields);
    for(unsigned j=0;j<32;j++)GC.parent[j]=m->root_sha256[j];
    if(operation==LN_N58_NATIVE_ROOT_GC_INTENT){
        if(!ln_n58_root_gc_intent(i,m,r,maps,context,&GC.proposal_work,&GC.proposal))return false;
        for(unsigned j=0;j<32;j++){GC.claim[j]=GC.proposal.claim[j];GC.digest[j]=GC.proposal.sha256[j];}
    }else if(operation==LN_N58_NATIVE_ROOT_GC_REPAIR){
        unsigned mask=7u&~(1u<<m->root->latest.state.victim);
        if(!ln_n58_recovery_scan_matches(maps,m->root,&m->root->latest,mask)||
           !ln_n58_context_scan_matches(context,m->root,&m->root->latest,mask)||
           !ln_n58_recovery_root_encode(&m->root->latest,GC.proposal_work.root,GC.projection))return false;
        static const uint8_t domain[8]={'L','N','N','4','G','C','R','1'};struct ln_sha256 h;
        ln_sha256_init(&h);ln_sha256_update(&h,domain,8);ln_sha256_update(&h,GC.parent,32);ln_sha256_finish(&h,GC.claim);
        for(unsigned j=0;j<32;j++)GC.digest[j]=GC.parent[j];
    }
    owner.write_epoch=owner.epoch;GC.active=true;return gc_scan_begin(false);
}
bool ln_n58_volume_raw_closed_gc_begin(const struct ln_n58_closed_root_authority *a,unsigned operation){
#ifdef STOCK_CONTROLLER_WRITER
    if(drain_controller||drain_save)return false;
#endif
    if(!span(a,sizeof(*a))||!span(a->source,sizeof(*a->source))||
       !span(a->region,sizeof(*a->region))||!span(a->installation,sizeof(*a->installation))||
       !separate(a,sizeof(*a),&GC,sizeof(GC))||!separate(a,sizeof(*a),&owner,sizeof(owner))||
       !separate(a->source,sizeof(*a->source),&GC,sizeof(GC))||
       !separate(a->region,sizeof(*a->region),&GC,sizeof(GC))||
       !separate(a->installation,sizeof(*a->installation),&GC,sizeof(GC))||
       !separate(a->source,sizeof(*a->source),&owner,sizeof(owner))||
       !separate(a->region,sizeof(*a->region),&owner,sizeof(owner))||
       !separate(a->installation,sizeof(*a->installation),&owner,sizeof(owner))||
       operation<LN_N58_NATIVE_ROOT_GC_INTENT||operation>LN_N58_NATIVE_ROOT_GC_CLOSE||
       !owner.active||owner.unsafe||owner.writer||owner.write_failed||activation.active||GC.active||rebind_owner||
       owner.source!=a->source||owner.epoch!=a->epoch||owner.epoch>=UINT32_MAX-2u||
       a->source->read!=read||a->source->context!=(void *)(uintptr_t)owner.epoch||
       owner.write_epoch>=owner.epoch||GC.epoch>=owner.epoch||a->source->active||
       a->source->unsafe_latched||!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_recovery_root_scan *h=&a->region->scan;
    if(h->latest.state.physical_blocks!=owner.blocks||h->latest.state.physical_bytes!=owner.bytes)return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==ln_read_le32(owner.ids+4)){
            if(profile)return false;profile=ln_n58_nand_profiles+n;
        }
    if(!profile||!profile->backup_candidate)return false;
    for(unsigned n=0;n<4;n++)if(!equal(owner.ids+16u*n+4,h->latest.state.chip_id[n],12))return false;
    unsigned mask=h->latest_pristine_mask,prefixes=15u;
    if(h->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT){
        if(h->latest.state.victim>=3u)return false;
        unsigned peers=7u&~(1u<<h->latest.state.victim);
        mask&=peers;prefixes=1u|(peers<<1);
    }
    if((operation!=LN_N58_NATIVE_ROOT_GC_REPAIR&&h->latest_pristine_mask!=7u)||
       !ln_n58_closed_root_current(a,mask,prefixes,&GC.closed_proof))return false;
    GC=(__typeof__(GC)){0};GC.closed=a;GC.installation=a->installation;GC.epoch=a->epoch;GC.operation=operation;
    hash(&h->latest,sizeof(h->latest),GC.parent_fields);
    for(unsigned n=0;n<32;n++)GC.parent[n]=a->root_sha256[n];
    if(operation==LN_N58_NATIVE_ROOT_GC_INTENT){
        if(!ln_n58_closed_root_gc_intent(a,&GC.proposal_work,&GC.proposal))return false;
        for(unsigned n=0;n<32;n++){GC.claim[n]=GC.proposal.claim[n];GC.digest[n]=GC.proposal.sha256[n];}
    }else if(operation==LN_N58_NATIVE_ROOT_GC_REPAIR){
        if(!ln_n58_recovery_root_encode(&h->latest,GC.proposal_work.root,GC.projection))return false;
        static const uint8_t domain[8]={'L','N','N','4','G','C','R','1'};
        struct ln_sha256 hash;
        ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);ln_sha256_update(&hash,GC.parent,32);ln_sha256_finish(&hash,GC.claim);
        for(unsigned n=0;n<32;n++)GC.digest[n]=GC.parent[n];
    }else if(h->latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT)return false;
    owner.write_epoch=owner.epoch;GC.active=true;return gc_scan_begin(false);
}
static bool gc_read(unsigned ce,unsigned row){
    uint8_t *out[]={GC.raw,GC.verify};
    for(unsigned j=0;j<2;j++){
        owner.source->active=true;
        enum ln_n58_recovery_read_result result=owner.source->read(owner.source->context,ce,row,out[j],owner.bytes);
        bool active=owner.source->active;owner.source->active=false;
        if(result!=LN_N58_RECOVERY_READ_IDLE||!active||owner.source->unsafe_latched||!ln_n58_nand_dma_idle()){
            if(result!=LN_N58_RECOVERY_READ_FAILED||owner.source->unsafe_latched||!ln_n58_nand_dma_idle())(void)uncertain();
            return gc_fail(2);
        }
    }
    return equal(GC.raw,GC.verify,owner.bytes)||gc_fail(3);
}
static bool gc_publish_begin(void){
    if(GC.closed){
        uint8_t sha[32];hash(GC.proposal_work.root,4096,sha);
        if(!gc_mount_proof()||!equal(sha,GC.digest,32)||
           !ln_n58_recovery_root_publish_begin(&GC.publisher,&GC.region.scan,GC.proposal_work.root,GC.claim,1u,
            0,0,0,GC.operation==LN_N58_NATIVE_ROOT_GC_CLOSE?&GC.audit:0,&GC.publish_work))return gc_fail(5);
        GC.phase=3;GC.sequence=0;return true;
    }
    if(!gc_mount_proof()||!ln_n58_recovery_root_publish_begin(&GC.publisher,&GC.region.scan,GC.proposal_work.root,GC.claim,1u,
        &GC.maps,&GC.context,&GC.context,GC.operation==LN_N58_NATIVE_ROOT_GC_CLOSE?&GC.audit:0,&GC.publish_work))return gc_fail(5);
    GC.phase=3;GC.sequence=0;return true;
}
static bool gc_inventory(void){
    if(GC.next<512u){
        unsigned role=GC.next/128u,row=GC.next%128u;
        const struct ln_n58_journal_root *r=&gc_head()->latest.state;
        unsigned ce=role?r->anchor_bank[role-1u]:r->primary_bank;
        unsigned first=(r->apple_bytes+1535u)/1536u;
        if(!gc_read(ce,row))return false;
        if(role&&row>=first){
            bool blank=true;for(unsigned j=0;j<owner.bytes;j++)if(GC.raw[j]!=255u){blank=false;break;}
            int bits=blank?-1:ln_n58_boot_page_decode(GC.raw,owner.bytes,true,GC.frame);
            enum ln_n58_recovery_page status=blank?LN_N58_RECOVERY_RAW_FF:bits<0?LN_N58_RECOVERY_OTHER:
                bits?LN_N58_RECOVERY_CORRECTED:LN_N58_RECOVERY_PRISTINE;
            if(GC.closed){
                if(bits==0&&equal(GC.frame+32,r->previous_sha256,32)){
                    for(unsigned j=0;j<1536;j++)GC.lineage[role-1u][j]=GC.frame[j];
                    GC.lineage_mask|=1u<<(role-1u);
                }
            }else if(!ln_n58_recovery_scan_page(&GC.maps,GC.scan_epoch,role-1u,row-first,status,GC.frame,GC.fragment)||
               !ln_n58_context_scan_page(&GC.context,GC.scan_epoch,role-1u,row-first,status,GC.frame,GC.fragment))return gc_fail(4);
            for(unsigned j=0;j<owner.bytes;j++)GC.raw[j]=GC.verify[j];
        }
        if(!ln_n58_recovery_region_page(&GC.region,GC.scan_epoch,role,row,LN_N58_REGION_READ,
            GC.raw,GC.frame,GC.projection))return gc_fail(4);
        GC.next++;return true;
    }
    unsigned mask=GC.operation==LN_N58_NATIVE_ROOT_GC_REPAIR?gc_mask():7u;
    unsigned prefixes=GC.operation==LN_N58_NATIVE_ROOT_GC_REPAIR?1u|(mask<<1):15u;
    if(!ln_n58_recovery_region_finish(&GC.region,GC.scan_epoch)||
       (GC.region.prefix_good&prefixes)!=prefixes||(GC.region.prefix_bad&prefixes)||
       GC.region.primary_tail_bad||GC.region.unreadable||
       (!GC.closed&&(!ln_n58_recovery_scan_finish(&GC.maps,GC.scan_epoch)||!ln_n58_context_scan_finish(&GC.context,GC.scan_epoch)||
       !ln_n58_recovery_scan_matches(&GC.maps,&GC.region.scan,&gc_head()->latest,mask)||
       !ln_n58_context_scan_matches(&GC.context,&GC.region.scan,&gc_head()->latest,mask))))return gc_fail(4);
    for(unsigned role=0;role<4;role++)if((prefixes&(1u<<role))&&GC.region.prefix_corrected[role])return gc_fail(4);
    unsigned required=GC.phase==4u?GC.publisher.required:
        GC.operation==LN_N58_NATIVE_ROOT_GC_REPAIR?0u:7u;
    if((GC.region.scan.latest_mask&required)!=required||(GC.region.scan.latest_pristine_mask&required)!=required||
       !equal(GC.region.scan.latest_digest,GC.phase==4u?GC.digest:GC.parent,32))return gc_fail(4);
    if(GC.phase==4u){
        if(!gc_mount_proof())return gc_fail(4);
        GC.complete=true;GC.active=false;GC.phase=5;return true;
    }
    if(GC.closed&&GC.operation==LN_N58_NATIVE_ROOT_GC_REPAIR&&
       gc_head()->latest.state.phase==LN_N58_JOURNAL_ROOT_STABLE){
        bool proved=false;
        for(unsigned a=0;a<3u;a++)for(unsigned b=a+1u;b<3u;b++)
            if((GC.lineage_mask&((1u<<a)|(1u<<b)))==((1u<<a)|(1u<<b))&&
               ln_n58_closed_root_gc_lineage(GC.closed,GC.lineage[a],a,GC.lineage[b],b,&GC.closed_proof))proved=true;
        if(!proved)return gc_fail(4);
    }
    if(GC.closed&&GC.operation==LN_N58_NATIVE_ROOT_GC_REPAIR&&
       !(GC.region.scan.latest_pristine_mask&gc_head()->latest_pristine_mask&gc_mask()))return gc_fail(4);
    if(GC.operation==LN_N58_NATIVE_ROOT_GC_CLOSE){
        if(!ln_n58_recovery_checkpoint_begin(&GC.audit,&GC.region.scan,GC.scan_epoch,
            GC.closed?0:GC.map,GC.closed?0:GC.maps.reference.bytes,GC.closed?0:GC.init,1u))return gc_fail(5);
        GC.next=0;GC.phase=2;return true;
    }
    return gc_publish_begin();
}
static bool gc_audit(void){
    const struct ln_n58_journal_root *r=&GC.region.scan.latest.state;
    if(GC.next<GC.region.scan.capacity){
        unsigned row=(r->apple_bytes+1535u)/1536u+GC.next;
        if(!gc_read(r->anchor_bank[r->victim],row))return false;
        bool blank=true;for(unsigned j=0;j<owner.bytes;j++)if(GC.raw[j]!=255u){blank=false;break;}
        int bits=blank?-1:ln_n58_boot_page_decode(GC.raw,owner.bytes,true,GC.frame);
        enum ln_n58_checkpoint_page kind=blank?LN_N58_CHECKPOINT_RAW_FF:bits<0?LN_N58_CHECKPOINT_TORN:
            bits?LN_N58_CHECKPOINT_CORRECTED:LN_N58_CHECKPOINT_PRISTINE;
        if(!ln_n58_recovery_checkpoint_page(&GC.audit,GC.scan_epoch,GC.next,kind,GC.frame,GC.projection,GC.fragment))return gc_fail(5);
        GC.next++;return true;
    }
    if(!ln_n58_recovery_checkpoint_finish(&GC.audit,GC.scan_epoch))return gc_fail(5);
    if(GC.closed){
        struct ln_n58_closed_root_authority fresh;
        if(!ln_n58_closed_root_bind(&fresh,GC.closed->source,GC.installation,&GC.region,GC.epoch,&GC.closed_proof)||
           !ln_n58_closed_root_gc_close(&fresh,&GC.audit,&GC.proposal_work,&GC.proposal))return gc_fail(5);
    }else if(!ln_n58_root_gc_close(GC.installation,&GC.region,&GC.maps,&GC.context,&GC.audit,&GC.proposal_work,&GC.proposal))return gc_fail(5);
    for(unsigned j=0;j<32;j++){GC.claim[j]=GC.proposal.claim[j];GC.digest[j]=GC.proposal.sha256[j];}
    return gc_publish_begin();
}
static bool gc_publish(void){
    struct ln_n58_root_action a;
    if(!ln_n58_recovery_root_publish_action(&GC.publisher,&a))return gc_fail(6);
    if(a.kind==LN_N58_ROOT_ACTION_DONE)return gc_scan_begin(true);
    if(a.sequence<=GC.sequence||a.physical_bytes!=owner.bytes||a.member>3u)return gc_fail(6);
    GC.sequence=a.sequence;
    struct ln_n58_root_event e={.sequence=a.sequence,.member=a.member,.ordinal=a.ordinal,.physical_bytes=a.physical_bytes};
    for(unsigned j=0;j<32;j++)e.claim[j]=a.claim[j];
    if(a.kind==LN_N58_ROOT_ACTION_IDLE)e.status=LN_N58_ROOT_OBS_IDLE;
    else{
        if(a.member>=3u||a.ordinal>=GC.region.scan.capacity)return gc_fail(6);
        const struct ln_n58_journal_root *r=&GC.region.scan.latest.state;
        unsigned ce=r->anchor_bank[a.member],row=(r->apple_bytes+1535u)/1536u+a.ordinal;
        if(a.kind==LN_N58_ROOT_ACTION_PROGRAM){
            if(!gc_mount_proof())return gc_fail(6);
            uint8_t digest[32];hash(GC.publish_work.raw,owner.bytes,digest);
            if(!equal(digest,a.physical_sha256,32))return gc_fail(6);
            if(write_result(ln_n58_volume_raw_boot_program(&owner,ce,row,owner.bytes,GC.publish_work.raw))!=LN_N58_RECOVERY_READ_IDLE)return gc_fail(6);
            e.status=LN_N58_ROOT_OBS_PROGRAM;
        }else if(a.kind==LN_N58_ROOT_ACTION_EMPTY||a.kind==LN_N58_ROOT_ACTION_COPY||a.kind==LN_N58_ROOT_ACTION_VERIFY){
            if(!gc_read(ce,row))return false;
            hash(GC.raw,owner.bytes,e.physical_sha256);
            e.status=a.kind==LN_N58_ROOT_ACTION_EMPTY?LN_N58_ROOT_OBS_RAW_FF:LN_N58_ROOT_OBS_READ;
        }else return gc_fail(6);
    }
    return ln_n58_recovery_root_publish_observe(&GC.publisher,&e)||gc_fail(6);
}
static bool gc_poll(struct ln_n58_wal_mount *m){
    if(!GC.active||GC.complete)return false;
    if(!gc_current(m))return gc_fail(7);
    if(GC.phase==1u||GC.phase==4u)return gc_inventory();
    if(GC.phase==2u)return gc_audit();
    if(GC.phase==3u)return gc_publish();
    return gc_fail(7);
}
bool ln_n58_volume_raw_root_gc_poll(struct ln_n58_wal_mount *m){
    return m&&!GC.closed&&GC.mount==m&&gc_poll(m);
}
bool ln_n58_volume_raw_closed_gc_poll(const struct ln_n58_closed_root_authority *a){
    return a&&GC.closed==a&&!GC.mount&&gc_poll(0);
}
bool ln_n58_volume_raw_root_gc_complete(struct ln_n58_wal_mount *m,uint8_t digest[32]){
    if(!m||GC.closed||GC.mount!=m||!GC.complete||GC.active||GC.phase!=5u||GC.error||!gc_current(m)||!gc_mount_proof()||
       !separate(digest,32,&GC,sizeof(GC))||!separate(digest,32,&owner,sizeof(owner))||
       !separate(digest,32,m,sizeof(*m))||!separate(digest,32,m->work,sizeof(*m->work))||
       !separate(digest,32,m->root,sizeof(*m->root))||!separate(digest,32,m->init,4096)||
       !separate(digest,32,m->map,m->map_bytes))return false;
    for(unsigned j=0;j<32;j++)digest[j]=GC.digest[j];return true;
}
bool ln_n58_volume_raw_closed_gc_complete(const struct ln_n58_closed_root_authority *a,uint8_t digest[32]){
    if(!a||GC.closed!=a||GC.mount||!GC.complete||GC.active||GC.phase!=5u||GC.error||!gc_current(0)||!gc_mount_proof()||
       !separate(digest,32,&GC,sizeof(GC))||!separate(digest,32,&owner,sizeof(owner))||
       !separate(digest,32,a,sizeof(*a))||!separate(digest,32,a->source,sizeof(*a->source))||
       !separate(digest,32,a->region,sizeof(*a->region))||
       !separate(digest,32,a->installation,sizeof(*a->installation)))return false;
    for(unsigned n=0;n<32;n++)digest[n]=GC.digest[n];return true;
}
#undef GC
