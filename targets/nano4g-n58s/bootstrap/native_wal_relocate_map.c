#include "native_wal_relocate_map.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static void fail(struct ln_n58_relocate_map *s,int error){s->error=error;s->active=s->complete=false;}
static void evidence(const struct ln_n58_relocate_map *s,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);static const uint8_t domain[]="LNN4RCAP1";
    ln_sha256_update(&h,domain,sizeof(domain)-1u);
    const uint32_t fields[]={s->epoch,s->capture_epoch,s->index,s->logical_group,s->virtual_group,s->bytes,
        s->retired,s->requalified,s->refreshed,s->refresh_epoch};
    ln_sha256_update(&h,(const uint8_t *)fields,sizeof(fields));
    ln_sha256_update(&h,(const uint8_t *)&s->io,sizeof(s->io));
    ln_sha256_update(&h,(const uint8_t *)&s->files,sizeof(s->files));
    ln_sha256_update(&h,(const uint8_t *)&s->mount,sizeof(s->mount));
    ln_sha256_update(&h,(const uint8_t *)&s->source,sizeof(s->source));
    ln_sha256_update(&h,s->root_sha256,32u);ln_sha256_update(&h,s->base_sha256,32u);
    ln_sha256_update(&h,s->published_base_sha256,32u);ln_sha256_update(&h,s->published_lease_sha256,32u);
    ln_sha256_update(&h,s->validated_lease_sha256,32u);
    ln_sha256_update(&h,(const uint8_t *)&s->published_lease_number,sizeof(s->published_lease_number));
    ln_sha256_update(&h,(const uint8_t *)s->logical_pages,s->index*sizeof(s->logical_pages[0]));
    ln_sha256_update(&h,(const uint8_t *)s->slices,s->index*sizeof(s->slices[0]));
    ln_sha256_update(&h,(const uint8_t *)&s->policy,sizeof(s->policy));
    ln_sha256_update(&h,(const uint8_t *)&s->reference,sizeof(s->reference));
    ln_sha256_update(&h,(const uint8_t *)&s->pins,sizeof(s->pins));
    ln_sha256_update(&h,s->table,s->bytes);ln_sha256_finish(&h,out);
}
static bool sealed(const struct ln_n58_relocate_map *s){
    if(!span(s,sizeof(*s))||!s->started||s->active||!s->complete||s->pending||s->error||
       !s->index||s->index>512u||s->bytes!=ln_n58_recovery_map_bytes(s->index)||
       s->reference.bytes!=s->bytes||s->reference.fragments!=(s->bytes+1403u)/1404u||
       !span(s->io,sizeof(*s->io))||!span(s->mount,sizeof(*s->mount))||!span(s->source,sizeof(*s->source))||
       !span(s->files,sizeof(*s->files))||!span(s->files->adapter,sizeof(*s->files->adapter)))return false;
    uint8_t digest[32];evidence(s,digest);return ln_bytes_equal(digest,s->evidence_sha256,32u)!=0;
}
bool ln_n58_relocate_map_valid(const struct ln_n58_relocate_map *s){
    if(!sealed(s)||!s->retired||!s->requalified)return false;
    struct ln_n58_wal_mount *m=s->mount;
    if(m->epoch!=s->epoch||m->source!=s->source||m->root_admission_epoch||
       !ln_n58_wal_mount_active_root_repair(m,s->epoch)||m->root->latest_mask!=7u||
       m->root->latest_pristine_mask!=7u||!ln_bytes_equal(m->root->latest_digest,s->root_sha256,32u)||
       !ln_bytes_equal(m->work->data.base_sha256,s->base_sha256,32u)||m->work->data.committed||
       m->work->data.base->logs||!ln_n58_wal_data_inventory_current(&m->work->data)||
       !ln_n58_recovery_map_validate(&s->policy,s->table,s->bytes,s->reference.sha256))return false;
    const struct ln_n58_wal_lease *lease=&m->work->leases.selected.lease;
    if(!ln_bytes_equal(m->work->leases.selected.sha256,s->validated_lease_sha256,32u)||
       !ln_bytes_equal(m->work->data.base_sha256,s->published_base_sha256,32u))return false;
    return s->refreshed?
        s->refresh_epoch>s->capture_epoch&&s->epoch>s->refresh_epoch&&s->published_lease_number!=UINT64_MAX&&
        lease->number==s->published_lease_number+1u&&
        ln_bytes_equal(lease->parent_sha256,s->published_lease_sha256,32u):
        !s->refresh_epoch&&lease->number==s->published_lease_number&&
        ln_bytes_equal(s->validated_lease_sha256,s->published_lease_sha256,32u);
}
static bool current(const struct ln_n58_relocate_map *s){
    const struct ln_n58_wal_mount *m=s->io->mount;
    return s->io->epoch==s->epoch&&m->epoch==s->epoch&&!m->root_admission_epoch&&
        ln_n58_wal_io_root_current(s->io,m->root,s->epoch)&&
        ln_bytes_equal(s->root_sha256,s->io->root_sha256,32u)&&
        ln_bytes_equal(s->base_sha256,m->work->data.base_sha256,32u)&&
        !m->work->data.committed&&!m->work->data.base->logs;
}
bool ln_n58_relocate_map_begin(struct ln_n58_relocate_map *s,struct ln_n58_wal_files *f,struct ln_n58_wal_io *io){
    if(!span(s,sizeof(*s))||((uintptr_t)s&31u)||s->started||!span(f,sizeof(*f))||!span(io,sizeof(*io))||
       !ln_n58_wal_io_buffer_available(io,s,sizeof(*s))||!ln_n58_wal_io_buffer_available(io,f,sizeof(*f))||
       !span(f->adapter,sizeof(*f->adapter))||f->adapter->io!=io||!f->adapter->bound||f->adapter->poisoned||
       f->adapter->pending||f->adapter->issued||f->adapter->waiting_rotation||f->adapter->buffer||
       !f->complete||f->active||f->pending||f->error||f->phase!=LN_N58_FILES_READY||(f->found&7u)!=7u||
       !ln_bytes_equal(f->root_sha256,io->root_sha256,32u)||f->fat.state||f->fat.mounted!=1u||
       !f->fat.write_proven||!f->fat.proof_base_valid||f->fat.sectors_per_cluster!=8u||
       f->fat.cluster_shift!=3u||(f->fat.data_start&7u)||f->file[2].epoch!=f->fat.epoch||
       f->file[2].size!=io->root.recovery_bytes||!f->file[2].size||f->file[2].size>512u*4096u||
       f->generation==UINT32_MAX||!span(io->mount,sizeof(*io->mount))||io->mount->root_admission_epoch||
       !ln_n58_wal_mount_active_root_repair(io->mount,io->epoch))return false;
    const struct ln_n58_wal_data *d=&io->mount->work->data;
    const struct ln_n58_recovery_policy *policy=&io->live->policy.context.recovery;
    if(d->committed||d->base->logs||!ln_n58_wal_data_inventory_current(d)||policy->banks!=4u||
       policy->blocks!=io->root.state.physical_blocks||policy->image_bytes!=io->root.recovery_bytes||
       policy->wal_abi!=io->root.wal_abi||!ln_bytes_equal(policy->image_sha256,io->root.recovery_sha256,32u)||
       !ln_bytes_equal(policy->installation_id,io->root.state.installation_id,32u)||
       !ln_bytes_equal(policy->mount_nonce,io->root.state.mount_nonce,32u))return false;
    *s=(struct ln_n58_relocate_map){.files=f,.io=io,.mount=io->mount,.source=io->mount->source,
        .epoch=io->epoch,.capture_epoch=io->epoch,.logical_group=UINT32_MAX,
        .virtual_group=UINT32_MAX,.started=true,.active=true,.policy=io->live->policy.context.recovery};
    __builtin_memcpy(s->root_sha256,io->root_sha256,32u);__builtin_memcpy(s->base_sha256,d->base_sha256,32u);
    __builtin_memcpy(s->published_base_sha256,io->live->lease.snapshot_sha256,32u);
    __builtin_memcpy(s->published_lease_sha256,io->live->lease_sha256,32u);
    s->published_lease_number=io->live->lease.number;
    ln_sha256_init(&s->hash);return true;
}
void ln_n58_relocate_map_poll(struct ln_n58_relocate_map *s){
    if(!s||!s->active)return;
    struct ln_fat32 *fat=&s->files->fat;
    if(s->pending){
        int r=ln_fat32_poll(fat);if(!r)return;s->pending=false;
        if(r!=LN_FAT32_DONE){fail(s,r);return;}
        if(!current(s)){fail(s,LN_FAT32_STALE);return;}
        unsigned bytes=s->io->root.recovery_bytes-s->index*4096u;if(bytes>4096u)bytes=4096u;
        if(fat->transferred!=bytes||fat->logical_cluster!=s->index||fat->within!=bytes||fat->cluster<2u||
           fat->cluster-2u>=fat->clusters){fail(s,LN_FAT32_CORRUPT);return;}
        uint64_t page=fat->data_start/8u+fat->cluster-2u;
        const struct ln_n58_wal_data *d=&s->io->mount->work->data;
        if(page>=s->io->live->policy.context.media_pages){fail(s,LN_FAT32_BOUNDS);return;}
        uint32_t lpn=s->io->live->policy.context.media_first_page+(uint32_t)page;
        struct ln_n58_wal_baseline_source source;
        if(!ln_n58_wal_baseline_lookup(d->base,lpn,&source)||!source.closed||source.lpn!=lpn||
           (s->index&&((lpn/512u)!=s->logical_group||source.virtual_block!=s->virtual_group))){
            fail(s,LN_FAT32_UNSUPPORTED);return;
        }
        s->logical_group=lpn/512u;s->virtual_group=source.virtual_block;
        s->logical_pages[s->index]=lpn;
        s->slices[s->index]=(struct ln_n58_recovery_slice){.row=source.row,.bytes=(uint16_t)bytes,.ce=source.ce};
        ln_sha256_update(&s->hash,s->readback,bytes);s->index++;
        if(s->index*4096u<s->io->root.recovery_bytes)return;
        uint8_t digest[32];ln_sha256_finish(&s->hash,digest);
        if(!ln_bytes_equal(digest,s->io->root.recovery_sha256,32u)){fail(s,LN_FAT32_CORRUPT);return;}
        s->bytes=ln_n58_recovery_map_bytes(s->index);
        if(!ln_n58_recovery_map_encode(&s->policy,s->slices,s->index,s->table,s->bytes)){fail(s,LN_FAT32_CORRUPT);return;}
        s->reference.bytes=s->bytes;s->reference.fragments=(s->bytes+1403u)/1404u;
        struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,s->table,s->bytes);
        ln_sha256_finish(&hash,s->reference.sha256);
        if(!ln_n58_recovery_pins_build(&s->pins,&s->policy,&s->reference,s->table,s->bytes)||
           !ln_n58_wal_baseline_decode(d->base->policy,d->init,&s->pins,d->base->wire,d->base->bytes,
               &s->baseline_work,&s->baseline)){
            fail(s,LN_FAT32_CORRUPT);return;
        }
        struct ln_n58_wal_state_view overlay;
        if(!ln_n58_wal_baseline_overlay(&s->baseline,&s->pins,d->overlay.wire,d->overlay.bytes,&overlay)){
            fail(s,LN_FAT32_CORRUPT);return;
        }
        evidence(s,s->evidence_sha256);s->complete=true;s->active=false;return;
    }
    if(!current(s)||s->files->generation==UINT32_MAX){fail(s,LN_FAT32_STALE);return;}
    unsigned bytes=s->io->root.recovery_bytes-s->index*4096u;if(bytes>4096u)bytes=4096u;
    if(!ln_fat32_read(fat,s->files->file+2,s->index*4096u,s->readback,bytes,++s->files->generation)){
        fail(s,LN_FAT32_IO);return;
    }s->pending=true;
}
bool ln_n58_relocate_map_retire(struct ln_n58_relocate_map *s){
    if(!sealed(s)||s->retired||s->requalified||!current(s)||s->io->busy||s->io->pending||s->io->mutating||
       !s->io->live->complete||s->io->live->active||s->io->live->error||s->io->live->unsafe_latched||
       s->io->live->verified_leases!=7u||s->io->live->mutation_started||
       !ln_bytes_equal(s->published_lease_sha256,s->io->live->lease_sha256,32u)||
       !ln_bytes_equal(s->published_base_sha256,s->io->live->lease.snapshot_sha256,32u))return false;
    s->io->opened=false;s->retired=true;evidence(s,s->evidence_sha256);return true;
}
static bool recovered_binding(struct ln_n58_relocate_map *s,struct ln_n58_wal_mount *m){
    if(!sealed(s)||!s->retired||s->requalified||m!=s->mount||m->source!=s->source||m->epoch<=s->capture_epoch||
       m->root_admission_epoch||!span(m->root,sizeof(*m->root))||!span(m->work,sizeof(*m->work))||
       !span(m->work->data.base,sizeof(*m->work->data.base))||
       m->root->latest_mask!=7u||m->root->latest_pristine_mask!=7u||
       !ln_bytes_equal(m->root->latest_digest,s->root_sha256,32u)||
       !ln_bytes_equal(m->work->data.base_sha256,s->published_base_sha256,32u)||
       m->work->data.committed||m->work->data.base->logs||
       !ln_n58_wal_data_inventory_current(&m->work->data))return false;
    return true;
}
static bool recovered_tuples(struct ln_n58_relocate_map *s,struct ln_n58_wal_mount *m){
    const struct ln_n58_wal_data *d=&m->work->data;
    for(unsigned n=0;n<s->index;n++){
        struct ln_n58_wal_baseline_source where;struct ln_n58_recovery_slice slice;
        if(!ln_n58_wal_baseline_lookup(d->base,s->logical_pages[n],&where)||!where.closed||
           s->logical_pages[n]/512u!=s->logical_group||where.virtual_block!=s->virtual_group||
           !ln_n58_recovery_map_slice(s->table,s->bytes,n,&slice)||slice.row!=where.row||slice.ce!=where.ce||
           slice.offset||slice.row!=s->slices[n].row||slice.ce!=s->slices[n].ce||slice.bytes!=s->slices[n].bytes)return false;
    }
    if(!ln_n58_wal_baseline_decode(d->base->policy,d->init,&s->pins,d->base->wire,d->base->bytes,
        &s->baseline_work,&s->baseline))return false;
    struct ln_n58_wal_state_view overlay;
    if(!ln_n58_wal_baseline_overlay(&s->baseline,&s->pins,d->overlay.wire,d->overlay.bytes,&overlay))return false;
    return true;
}
static void qualified(struct ln_n58_relocate_map *s,struct ln_n58_wal_mount *m){
    s->mount=m;s->epoch=m->epoch;s->requalified=true;
    __builtin_memcpy(s->validated_lease_sha256,m->work->leases.selected.sha256,32u);
    const struct ln_n58_wal_data *d=&m->work->data;
    __builtin_memcpy(s->base_sha256,d->base_sha256,32u);evidence(s,s->evidence_sha256);
}
bool ln_n58_relocate_map_requalify(struct ln_n58_relocate_map *s,struct ln_n58_wal_mount *m){
    if(!recovered_binding(s,m)||!ln_n58_wal_mount_active_root_repair(m,m->epoch)||
       !ln_bytes_equal(m->work->leases.selected.sha256,s->published_lease_sha256,32u)||
       m->work->leases.selected.lease.number!=s->published_lease_number||!recovered_tuples(s,m))return false;
    qualified(s,m);return true;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_relocate_map_refresh_eligible(struct ln_n58_relocate_map *s,struct ln_n58_wal_mount *m){
    return recovered_binding(s,m)&&ln_n58_wal_mount_metadata_checkpoint(m,m->epoch)&&
        !s->refreshed&&!s->refresh_epoch&&s->published_lease_number!=UINT64_MAX&&
        m->work->leases.selected.lease.number==s->published_lease_number&&
        ln_bytes_equal(m->work->leases.selected.sha256,s->published_lease_sha256,32u)&&recovered_tuples(s,m);
}
bool ln_n58_relocate_map_requalify_refreshed(struct ln_n58_relocate_map *s,struct ln_n58_wal_mount *m,
    const uint8_t child[32],uint32_t epoch){
    if(!span(child,32u)||!recovered_binding(s,m)||!ln_n58_wal_mount_active_root_repair(m,m->epoch)||
       s->refreshed||s->refresh_epoch||epoch<=s->capture_epoch||m->epoch<=epoch||
       s->published_lease_number==UINT64_MAX||
       m->work->leases.selected.lease.number!=s->published_lease_number+1u||
       !ln_bytes_equal(m->work->leases.selected.lease.parent_sha256,s->published_lease_sha256,32u)||
       !ln_bytes_equal(m->work->leases.selected.sha256,child,32u)||!recovered_tuples(s,m))return false;
    s->refreshed=true;s->refresh_epoch=epoch;qualified(s,m);return true;
}
#endif
