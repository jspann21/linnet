#include "native_wal_mount.h"
#include "native_wal_media.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
_Static_assert(sizeof(struct ln_n58_wal_mount_work)<=0x00100000u,"Native mount exceeds recovery workspace");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool fail(struct ln_n58_wal_mount *m,unsigned error){
    m->error=error;m->active=m->complete=m->ready=false;m->phase=LN_N58_WAL_MOUNT_FAILED;
    m->source->active=false;return false;
}
static bool root_current(struct ln_n58_wal_mount *m){
    struct ln_n58_wal_mount_work *w=m->work;
    uint8_t sha[32];
    if(!ln_n58_recovery_root_encode(&m->root->latest,w->decoded,w->scratch.projection))return false;
    digest(w->decoded,4096,sha);
    return equal(sha,m->root_sha256,32)&&equal(sha,m->root->latest_digest,32)&&
        ln_n58_context_validate(&w->policy.context,m->init,m->root->latest.state.context_sha256)&&
        ln_n58_recovery_map_validate(&w->policy.context.recovery,m->map,m->map_bytes,m->root->latest.map.sha256);
}
bool ln_n58_wal_mount_begin(struct ln_n58_wal_mount *m,const struct ln_n58_recovery_root_scan *h,
    const uint8_t *init,const uint8_t *map,unsigned bytes,struct ln_n58_recovery_source *s,
    struct ln_n58_wal_mount_work *w){
    const void *a[]={m,h,init,map,s,w};const unsigned n[]={sizeof(*m),sizeof(*h),4096,bytes,sizeof(*s),sizeof(*w)};
    for(unsigned j=0;j<6;j++){if(!span(a[j],n[j]))return false;for(unsigned k=0;k<j;k++)if(!separate(a[j],n[j],a[k],n[k]))return false;}
    if(((uintptr_t)m&3u)||((uintptr_t)h&7u)||((uintptr_t)s&3u)||((uintptr_t)w&31u)||
       m->active||m->unsafe_latched||s->active||s->unsafe_latched||!s->read||!s->epoch||s->epoch==UINT32_MAX||
       s->epoch<=m->epoch||h->epoch!=s->epoch||!h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       h->next!=3u*h->capacity||!h->latest_mask||(h->latest_mask&~7u)||
       !(h->latest.state.flags&LN_N58_JOURNAL_ROOT_OPEN)||ln_read_le32(init+20)!=LN_N58_CONTEXT_INIT)return false;
    struct ln_n58_context_policy context;
    struct ln_n58_recovery_policy policy;struct ln_n58_recovery_reference reference;
    if(!ln_n58_recovery_root_scan_map(h,s->epoch,&policy,&reference)||bytes!=reference.bytes||
       !ln_n58_context_policy_from_root(&h->latest,&context)||
       !ln_n58_context_validate(&context,init,h->latest.state.context_sha256)||
       !ln_n58_recovery_map_validate(&policy,map,bytes,reference.sha256)||
       ln_read_le32(init+52)!=h->latest.state.control_usn||ln_read_le32(init+56)!=h->latest.state.data_sequence||
       !equal(init+208,h->latest.state.vfl_sha256,128)||!equal(init+336,h->latest.state.factory_sha256,128))return false;
    for(unsigned j=0;j<3;j++)if(ln_read_le16(init+64+2u*j)!=h->latest.state.controls[j])return false;
    if(!ln_n58_wal_policy_build(&context,init,h->latest.state.context_sha256,&w->policy))return false;
    *m=(struct ln_n58_wal_mount){.root=h,.init=init,.map=map,.map_bytes=bytes,.source=s,.work=w,
        .epoch=s->epoch,.physical_bytes=h->latest.state.physical_bytes,.phase=LN_N58_WAL_MOUNT_LEASES};
    for(unsigned j=0;j<32;j++)m->root_sha256[j]=h->latest_digest[j];
    if(!root_current(m))return false;
    w->pins=(struct ln_n58_recovery_pins){0};
    if(!ln_n58_recovery_pins_build(&w->pins,&policy,&reference,map,bytes))return false;
    w->leases=(struct ln_n58_wal_scan){0};w->snapshot=(struct ln_n58_wal_snapshot){0};
    w->heads=(struct ln_n58_wal_heads){0};w->data=(struct ln_n58_wal_data){0};
    if(!ln_n58_wal_scan_begin(&w->leases,&w->policy,s->epoch))return false;
    m->active=true;return true;
}
static enum ln_n58_wal_page read_page(struct ln_n58_wal_mount *m,unsigned unit,unsigned page,
    enum ln_n58_wal_media_kind wanted){
    struct ln_n58_wal_mount_work *w=m->work;const struct ln_n58_wal_unit *u=w->policy.unit+unit;
    m->source->active=true;
    enum ln_n58_recovery_read_result result=m->source->read(m->source->context,u->ce,(uint32_t)u->block*128u+page,w->raw,m->physical_bytes);
    if(m->source->epoch!=m->epoch||!m->source->active||m->source->unsafe_latched||
       (result!=LN_N58_RECOVERY_READ_IDLE&&result!=LN_N58_RECOVERY_READ_FAILED)){
        m->source->unsafe_latched=m->unsafe_latched=true;m->source->active=false;return LN_N58_WAL_UNCERTAIN;
    }
    m->source->active=false;
    if(result==LN_N58_RECOVERY_READ_FAILED)return LN_N58_WAL_UNREADABLE;
    unsigned corrected;
    enum ln_n58_wal_media_kind kind=ln_n58_wal_media_decode(w->raw,m->physical_bytes,m->root->latest.state.parity[u->ce],w->decoded,&corrected);
    if(kind==LN_N58_WAL_MEDIA_UNREADABLE)return LN_N58_WAL_UNREADABLE;
    m->corrected_bits+=corrected;
    /* The all-unit lease census also sees BASE fragments. Preserve weak
     * snapshot evidence even for an orphan that has no lease header. The
     * normal one-new-domain budget and all3 replacement barriers apply;
     * marking it unreadable never authorizes use of corrected write data. */
    /* Corrected BASE pages remain consumed and recoverable. Corrections are
     * counted above and remain distinct from pristine in the snapshot reader;
     * only undecodable pages consume the unreadable-domain fault budget. */
    return kind==LN_N58_WAL_MEDIA_FF?LN_N58_WAL_RAW_FF:kind!=wanted?LN_N58_WAL_OTHER:
        corrected?LN_N58_WAL_CORRECTED:LN_N58_WAL_PRISTINE;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static void blank_census(const struct ln_n58_wal_mount *m,uint32_t mask[3],uint8_t sha[32]){
    const struct ln_n58_wal_scan *s=&m->work->leases;
    for(unsigned i=0;i<3u;i++)mask[i]=0;
    for(unsigned i=0;i<s->policy.units;i++){
        uint32_t bit=1u<<(i%32u);
        if(!s->high_water[i]&&!s->unit_identity[i]&&
           !((s->unreadable[i/32u]|s->damaged[i/32u])&bit)&&
           !(s->selected.lease.retired[i/8u]&(1u<<(i%8u))))mask[i/32u]|=bit;
    }
    struct ln_sha256 h;ln_sha256_init(&h);
    ln_sha256_update(&h,m->root_sha256,32);
    ln_sha256_update(&h,(const uint8_t *)&m->epoch,sizeof(m->epoch));
    ln_sha256_update(&h,(const uint8_t *)&s->policy,sizeof(s->policy));
    ln_sha256_update(&h,(const uint8_t *)mask,3u*sizeof(*mask));
    ln_sha256_finish(&h,sha);
}
bool ln_n58_wal_mount_blank_units(const struct ln_n58_wal_mount *m,uint32_t mask[3]){
    if(!m||!m->work||m->root_admission_epoch||!m->ready||!m->complete||m->error||m->unsafe_latched)return false;
    const struct ln_n58_wal_scan *s=&m->work->leases;
    if(!s->complete||s->error||s->unsafe_latched||s->epoch!=m->epoch||!s->policy.units||
       s->policy.units>LN_N58_WAL_UNITS||s->next!=128u*s->policy.units)return false;
    uint8_t sha[32];blank_census(m,mask,sha);
    return equal(sha,m->blank_census_sha256,32);
}
#endif
bool ln_n58_wal_mount_poll(struct ln_n58_wal_mount *m,uint32_t epoch){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!m->active||m->epoch!=epoch)return false;
    if(m->source->epoch!=epoch||m->source->unsafe_latched||m->unsafe_latched){m->unsafe_latched=true;return fail(m,1);}
    struct ln_n58_wal_mount_work *w=m->work;
    if(m->phase==LN_N58_WAL_MOUNT_LEASES){
        if(w->leases.next<w->policy.units*128u){
            unsigned unit=w->leases.next/128u,page=w->leases.next%128u;
            enum ln_n58_wal_page status=read_page(m,unit,page,LN_N58_WAL_MEDIA_LEASE);
            if(!ln_n58_wal_scan_page(&w->leases,epoch,unit,page,status,w->decoded))return fail(m,2);return true;
        }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if((m->blank_verified_epoch||m->retained_blank[0]||m->retained_blank[1]||m->retained_blank[2])&&
           m->blank_verified_epoch!=epoch)return fail(m,2);
#endif
        if(!ln_n58_wal_scan_finish(&w->leases,epoch))return fail(m,2);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(w->leases.result==LN_N58_WAL_SCAN_SELECTED){
            uint32_t blank[3];blank_census(m,blank,m->blank_census_sha256);
        }
#endif
        if(w->leases.result!=LN_N58_WAL_SCAN_SELECTED){
            if(!root_current(m))return fail(m,8);
            m->active=false;m->complete=true;m->phase=LN_N58_WAL_MOUNT_RECOVERY_ONLY;return true;
        }
        if(!ln_n58_wal_snapshot_begin(&w->snapshot,&w->leases,epoch,w->blob,w->leases.selected.lease.snapshot_bytes))return fail(m,3);
        m->phase=LN_N58_WAL_MOUNT_BASE;return true;
    }
    if(m->phase==LN_N58_WAL_MOUNT_BASE){
        unsigned unit,page;
        if(ln_n58_wal_snapshot_next(&w->snapshot,&unit,&page)){
            enum ln_n58_wal_page status=read_page(m,unit,page,LN_N58_WAL_MEDIA_SNAPSHOT);
            if(!ln_n58_wal_snapshot_page(&w->snapshot,epoch,unit,page,status,w->decoded,w->scratch.fragment))return fail(m,3);return true;
        }
        if(!ln_n58_wal_snapshot_finish(&w->snapshot,epoch)||!ln_n58_wal_heads_begin(&w->heads,&w->leases,&w->snapshot,epoch,w->head))return fail(m,3);
        m->phase=LN_N58_WAL_MOUNT_HEADS;return true;
    }
    if(m->phase==LN_N58_WAL_MOUNT_HEADS){
        if(w->heads.next<384u){
            unsigned member=w->heads.next/128u,page=w->heads.next%128u,unit=w->heads.lease.members[member];
            enum ln_n58_wal_page status=read_page(m,unit,page,LN_N58_WAL_MEDIA_HEAD);
            if(!ln_n58_wal_heads_page(&w->heads,epoch,unit,page,status,w->decoded))return fail(m,4);return true;
        }
        if(!ln_n58_wal_heads_finish(&w->heads,epoch))return fail(m,4);
        m->phase=LN_N58_WAL_MOUNT_DECODE;return true;
    }
    if(m->phase==LN_N58_WAL_MOUNT_DECODE){
        if(!ln_n58_wal_baseline_decode(&w->policy,m->init,&w->pins,w->blob,w->snapshot.lease.snapshot_bytes,&w->baseline_work,&w->baseline)||
           ln_read_le32(w->baseline.wire+28)!=m->physical_bytes)return fail(m,5);
        for(unsigned ce=0;ce<4;ce++)if(w->baseline.wire[80+ce]!=m->root->latest.state.parity[ce])return fail(m,5);
        const uint8_t *body=w->heads.selected.generation?w->head+256:w->baseline.section[8];
        unsigned bytes=w->heads.selected.generation?w->heads.selected.body_bytes:w->baseline.size[8];
        if(!ln_n58_wal_data_begin(&w->data,&w->baseline,&w->pins,m->init,body,bytes,m->source,epoch,
            w->index,ln_read_le32(body+24)*128u,&w->data_work))return fail(m,6);
        m->phase=LN_N58_WAL_MOUNT_DATA;return true;
    }
    if(m->phase==LN_N58_WAL_MOUNT_DATA){
        if(w->data.next<w->data.slots){if(!ln_n58_wal_data_step(&w->data,epoch))return fail(m,6);return true;}
        if(!ln_n58_wal_data_finish(&w->data,epoch)||!root_current(m))return fail(m,7);
        m->phase=LN_N58_WAL_MOUNT_READY;m->active=false;m->complete=m->ready=true;return true;
    }
    return fail(m,8);
}
bool ln_n58_wal_mount_read512(struct ln_n58_wal_mount *m,uint32_t epoch,uint64_t sector,uint8_t *out){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!m->ready||!m->complete||m->active||m->unsafe_latched||m->epoch!=epoch||
       m->phase!=LN_N58_WAL_MOUNT_READY||!separate(m,sizeof(*m),out,512)||!separate(m->work,sizeof(*m->work),out,512)||
       !separate(m->root,sizeof(*m->root),out,512)||!separate(m->init,4096,out,512)||!separate(m->map,m->map_bytes,out,512)||
       !separate(m->source,sizeof(*m->source),out,512))return false;
    if(ln_n58_wal_data_read512(&m->work->data,epoch,sector,out))return true;
    if(m->source->unsafe_latched){m->unsafe_latched=true;return fail(m,1);}
    if(!m->work->data.complete)return fail(m,6);
    return false;
}
bool ln_n58_wal_mount_original_replay(struct ln_n58_wal_mount *m,uint32_t epoch){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||m->epoch!=epoch||m->active||!m->complete||m->ready||
       m->unsafe_latched||m->error||m->phase!=LN_N58_WAL_MOUNT_RECOVERY_ONLY||
       !span(m->source,sizeof(*m->source))||m->source->epoch!=epoch||m->source->active||
       m->source->unsafe_latched||!m->source->read||!span(m->root,sizeof(*m->root))||
       m->root->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL||
       !span(m->work,sizeof(*m->work)))return false;
    const struct ln_n58_wal_scan *s=&m->work->leases;
    if(!s->complete||s->active||s->error||s->unsafe_latched||s->epoch!=epoch||
       s->next!=s->policy.units*128u||s->result==LN_N58_WAL_SCAN_SELECTED||
       (s->result!=LN_N58_WAL_SCAN_EMPTY&&s->result!=LN_N58_WAL_SCAN_ORPHANS)||!root_current(m))return false;
    return ln_n58_context_original_admission(&m->work->policy.context,m->init,
        m->root->latest.state.context_sha256);
}
static bool original_audit_eligible(struct ln_n58_wal_mount *m,uint32_t epoch,bool repair,unsigned ownership){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!epoch||m->epoch!=epoch||m->active||!m->complete||!m->ready||
       m->unsafe_latched||m->error||m->phase!=LN_N58_WAL_MOUNT_READY||
       !span(m->source,sizeof(*m->source))||m->source->epoch!=epoch||m->source->active||
       m->source->unsafe_latched||!m->source->read||!span(m->root,sizeof(*m->root))||
       m->root->latest.native_ownership!=ownership||
       !m->root->complete||m->root->active||m->root->error||m->root->unsafe_latched||m->root->epoch!=epoch||
       !m->root->capacity||m->root->capacity>126u||m->root->next!=3u*m->root->capacity||
       m->root->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||!m->root->latest_mask||(m->root->latest_mask&~7u)||
       (m->root->latest_pristine_mask&~m->root->latest_mask)||m->root->unreadable_mask||
       (!repair&&(m->root->latest_mask!=7u||m->root->latest_pristine_mask!=7u))||
       !span(m->work,sizeof(*m->work))||!root_current(m))return false;
    const struct ln_n58_wal_mount_work *w=m->work;
    if(!w->leases.complete||w->leases.active||w->leases.error||w->leases.unsafe_latched||w->leases.epoch!=epoch||
       w->leases.result!=LN_N58_WAL_SCAN_SELECTED||!w->heads.complete||w->heads.active||w->heads.error||
       w->heads.unsafe_latched||w->heads.epoch!=epoch||w->heads.selected.generation||
       !w->data.complete||w->data.active||w->data.error||w->data.unsafe_latched||w->data.epoch!=epoch||
       w->data.committed||w->data.next!=w->data.slots||w->data.source!=m->source||w->data.base!=&w->baseline||
       w->data.pins!=&w->pins||w->data.init!=m->init||w->baseline.policy!=&w->policy||
       !ln_n58_context_original_admission(&w->policy.context,m->init,m->root->latest.state.context_sha256)||
       !ln_n58_wal_baseline_original(&w->baseline,m->init))return false;
    return true;
}
bool ln_n58_wal_mount_initial_rollback(struct ln_n58_wal_mount *m,uint32_t epoch){return original_audit_eligible(m,epoch,false,LN_N58_RECOVERY_NATIVE_INITIAL);}
bool ln_n58_wal_mount_initial_repair(struct ln_n58_wal_mount *m,uint32_t epoch){return original_audit_eligible(m,epoch,true,LN_N58_RECOVERY_NATIVE_INITIAL);}
static bool activation_mount_proof(struct ln_n58_wal_mount *m,uint32_t epoch,bool repair){
    if(!original_audit_eligible(m,epoch,repair,repair?LN_N58_RECOVERY_NATIVE_ACTIVE:LN_N58_RECOVERY_NATIVE_INITIAL))return false;
    struct ln_n58_wal_mount_work *w=m->work;
    if(!ln_n58_wal_policy_valid(&w->policy)||
       !equal(&w->leases.policy,&w->policy,sizeof(w->policy))||
       w->leases.next!=w->policy.units*128u||w->leases.selected.members!=7u||w->leases.selected.pristine!=7u||
       !w->snapshot.complete||w->snapshot.active||w->snapshot.error||w->snapshot.unsafe_latched||
       w->snapshot.epoch!=epoch||w->snapshot.complete_mask!=7u||w->snapshot.pristine_mask!=7u||
       w->snapshot.unreadable_mask||w->snapshot.data!=w->blob||
       !equal(&w->snapshot.policy,&w->policy,sizeof(w->policy))||
       !equal(w->snapshot.lease_sha256,w->leases.selected.sha256,32)||
       !equal(w->heads.lease_sha256,w->leases.selected.sha256,32)||
       w->heads.next!=384u||w->heads.members||w->heads.pristine||
       !w->snapshot.parts||w->snapshot.parts!=ln_n58_wal_snapshot_parts(w->snapshot.lease.snapshot_bytes)||
       w->snapshot.next!=3u*w->snapshot.parts||
       w->baseline.wire!=w->blob||w->baseline.bytes!=w->snapshot.lease.snapshot_bytes||
       w->data.overlay.wire!=w->baseline.overlay.wire||w->data.overlay.bytes!=w->baseline.overlay.bytes||
       !w->data.slots||w->data.slots>LN_N58_WAL_DATA_SLOTS||w->data.overlay.units>80u||
       w->data.slots!=w->data.overlay.units*128u)return false;
    for(unsigned n=0;n<3;n++)if(w->leases.unreadable[n]||w->heads.unreadable[n]||w->data.unreadable[n])return false;
    for(unsigned n=0;n<32;n++)if(w->snapshot.lease.parent_sha256[n])return false;
    for(unsigned n=0;n<10;n++)if(w->snapshot.lease.retired[n])return false;
    for(unsigned n=0;n<w->data.overlay.units;n++)if(w->data.high_water[n]||w->data.physical_high_water[n])return false;
    if(!ln_n58_wal_scan_selected(&w->leases,epoch,w->decoded)||
       !equal(w->decoded,w->heads.lease_wire,4096)||
       !ln_n58_wal_lease_encode(&w->policy,&w->snapshot.lease,w->scratch.projection)||
       !equal(w->decoded,w->scratch.projection,4096))return false;
    uint8_t sha[32];digest(w->blob,w->baseline.bytes,sha);
    if(!equal(sha,w->snapshot.lease.snapshot_sha256,32)||!equal(sha,w->data.base_sha256,32))return false;
    digest(w->data.overlay.wire,w->data.overlay.bytes,sha);
    return equal(sha,w->data.overlay_sha256,32);
}
bool ln_n58_wal_mount_initial_activation(struct ln_n58_wal_mount *m,uint32_t epoch){return activation_mount_proof(m,epoch,false);}
bool ln_n58_wal_mount_active_repair(struct ln_n58_wal_mount *m,uint32_t epoch){return activation_mount_proof(m,epoch,true);}
static bool active_root_proof(struct ln_n58_wal_mount *m,uint32_t epoch,bool collection,uint32_t base_pristine,uint32_t root_epoch){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!epoch||m->epoch!=epoch||m->active||!m->complete||!m->ready||
       m->unsafe_latched||m->error||m->phase!=LN_N58_WAL_MOUNT_READY||
       !span(m->source,sizeof(*m->source))||m->source->epoch!=epoch||m->source->active||
       m->source->unsafe_latched||!m->source->read||!span(m->root,sizeof(*m->root))||
       !span(m->work,sizeof(*m->work)))return false;
    const struct ln_n58_recovery_root_scan *r=m->root;
    if(!r->complete||r->active||r->error||r->unsafe_latched||r->epoch!=root_epoch||r->unreadable_mask||
       !r->capacity||r->capacity>126u||r->next!=3u*r->capacity||!r->latest_mask||(r->latest_mask&~7u)||
       (r->latest_pristine_mask&~r->latest_mask)||r->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
       r->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||
       r->latest.state.phase!=(collection?LN_N58_JOURNAL_ROOT_INTENT:LN_N58_JOURNAL_ROOT_STABLE)||
       (collection&&r->latest.state.victim>=3u)||
       !root_current(m))return false;
    struct ln_n58_wal_mount_work *w=m->work;
    const struct ln_n58_wal_data *d=&w->data;
    if(!w->leases.complete||w->leases.active||w->leases.error||w->leases.unsafe_latched||w->leases.epoch!=epoch||
       w->leases.result!=LN_N58_WAL_SCAN_SELECTED||w->leases.next!=w->policy.units*128u||
       w->leases.selected.members!=7u||w->leases.selected.pristine!=7u||
       !w->snapshot.complete||w->snapshot.active||w->snapshot.error||w->snapshot.unsafe_latched||
       w->snapshot.epoch!=epoch||w->snapshot.complete_mask!=7u||w->snapshot.pristine_mask!=base_pristine||
       w->snapshot.next!=3u*w->snapshot.parts||w->snapshot.parts!=ln_n58_wal_snapshot_parts(w->snapshot.lease.snapshot_bytes)||
       w->snapshot.data!=w->blob||w->snapshot.unreadable_mask||
       w->snapshot.lease.number!=w->leases.selected.lease.number||
       !w->heads.complete||w->heads.active||w->heads.error||w->heads.unsafe_latched||w->heads.epoch!=epoch||
       w->heads.next!=384u||w->heads.wire!=w->head||
       !d->complete||d->active||d->error||d->unsafe_latched||d->epoch!=epoch||d->next!=d->slots||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||d->slots!=d->overlay.units*128u||
       d->source!=m->source||d->base!=&w->baseline||d->pins!=&w->pins||d->init!=m->init||
       d->entry!=w->index||d->work!=&w->data_work||
       w->baseline.policy!=&w->policy||w->baseline.wire!=w->blob||
       w->baseline.bytes!=w->snapshot.lease.snapshot_bytes)return false;
    /* HEAD inventory inherits the metadata census. Retired domains cannot
     * supply selected records, but their retained unreadable evidence must
     * not block Root publication. Live HEAD, BASE and DATA stay strict. */
    if(!ln_n58_wal_unreadable_retired(&w->policy,&w->leases.selected.lease,w->leases.unreadable)||
       !ln_n58_wal_unreadable_retired(&w->policy,&w->leases.selected.lease,w->heads.unreadable))return false;
    for(unsigned n=0;n<3u;n++)if(d->unreadable[n])return false;
    if(!ln_n58_wal_scan_selected(&w->leases,epoch,w->decoded)||
       !equal(w->decoded,w->heads.lease_wire,4096)||
       !ln_n58_wal_lease_encode(&w->policy,&w->snapshot.lease,w->scratch.projection)||
       !equal(w->decoded,w->scratch.projection,4096))return false;
    uint8_t sha[32];digest(w->blob,w->baseline.bytes,sha);
    if(!equal(sha,w->snapshot.lease.snapshot_sha256,32)||!equal(sha,d->base_sha256,32))return false;
    if(w->heads.selected.generation){
        struct ln_n58_wal_head head;
        if(w->heads.members!=7u||w->heads.pristine!=7u||
           !ln_n58_wal_head_decode(&w->policy,w->heads.lease_wire,w->head,&head)||
           head.generation!=w->heads.selected.generation||head.body_bytes!=d->overlay.bytes||
           d->overlay.wire!=w->head+256u)return false;
        digest(w->head,4096,sha);if(!equal(sha,w->heads.head_sha256,32))return false;
    }else if(w->heads.members||w->heads.pristine||d->overlay.wire!=w->baseline.overlay.wire||
        d->overlay.bytes!=w->baseline.overlay.bytes)return false;
    digest(d->overlay.wire,d->overlay.bytes,sha);return equal(sha,d->overlay_sha256,32);
}
bool ln_n58_wal_mount_active_root_repair(struct ln_n58_wal_mount *m,uint32_t epoch){
    return active_root_proof(m,epoch,false,7u,epoch);
}
bool ln_n58_wal_mount_root_gc_recovery(struct ln_n58_wal_mount *m,uint32_t epoch){
    return active_root_proof(m,epoch,true,7u,epoch);
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_mount_merge_source(struct ln_n58_wal_mount *m,uint32_t epoch){
    return m&&m->root&&(!m->root_admission_epoch||m->root_admission_epoch<epoch)&&
        active_root_proof(m,epoch,false,7u,m->root_admission_epoch?m->root_admission_epoch:epoch);
}
bool ln_n58_wal_mount_metadata_checkpoint(struct ln_n58_wal_mount *m,uint32_t epoch){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||m->root_admission_epoch||
       !span(m->work,sizeof(*m->work))||((uintptr_t)m->work&31u))return false;
    const struct ln_n58_wal_mount_work *w=m->work;
    uint32_t pristine=w->snapshot.pristine_mask;
    if((pristine!=3u&&pristine!=5u&&pristine!=6u)||w->snapshot.damaged_mask||w->heads.damaged_mask||
       w->heads.selected.generation||w->data.committed||w->baseline.logs)return false;
    for(unsigned n=0;n<3u;n++)if(w->leases.damaged[n]||w->leases.unreadable[n]||w->heads.unreadable[n])return false;
    if(!active_root_proof(m,epoch,false,pristine,epoch)||m->root->latest_mask!=7u||
       m->root->latest_pristine_mask!=7u||m->root->damaged_mask)return false;
    return ln_n58_wal_data_inventory_current(&w->data);
}
#endif
