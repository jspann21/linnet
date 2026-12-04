#include "native_wal_io.h"
#include "native_wal_reclaim.h"
#include "native_wal_verify.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
uint8_t ln_n58_os_media_snapshot[LN_N58_WAL_SNAPSHOT_MAX]
    __attribute__((section(".media_workspace.snapshot"),aligned(32)));
#endif
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
/* Exclude the complete recovered workspace, not just the currently selected
 * BASE: adoption alternates transaction storage while earlier views stay live. */
static bool disjoint(const struct ln_n58_wal_mount *m,const struct ln_n58_wal_publish *p,
    const void *out,unsigned bytes){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!separate(out,bytes,ln_n58_os_media_snapshot,sizeof(ln_n58_os_media_snapshot)))return false;
#endif
    const struct ln_n58_wal_data *d=&m->work->data;
    if(!span(d->base,sizeof(*d->base)))return false;
    const void *v[]={m,m->root,m->init,m->map,m->source,m->work,p,p->work,p->snapshot,p->writer};
    const unsigned n[]={sizeof(*m),sizeof(*m->root),4096,m->map_bytes,sizeof(*m->source),sizeof(*m->work),
        sizeof(*p),sizeof(*p->work),p->lease.snapshot_bytes,sizeof(*p->writer)};
    for(unsigned j=0;j<10u;j++)if(!separate(out,bytes,v[j],n[j]))return false;
    const void *data[]={d->base,d->base->wire,d->base->work,d->base->policy,d->pins,d->init,
        d->overlay.wire,d->entry,d->work};
    const unsigned size[]={sizeof(*d->base),d->base->bytes,sizeof(*d->base->work),sizeof(*d->base->policy),
        sizeof(*d->pins),4096,d->overlay.bytes,d->slots*sizeof(*d->entry),sizeof(*d->work)};
    for(unsigned j=0;j<9u;j++)if(!separate(out,bytes,data[j],size[j]))return false;
    return true;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static bool read_run_bound(const struct ln_n58_wal_mount_work *work){
    return work->data.work==&work->data_work&&work->data.entry==work->index;
}
#endif
static bool current_view(struct ln_n58_wal_io *s,bool retired_read_fault){
    struct ln_n58_wal_mount *m=s->mount;struct ln_n58_wal_publish *p=s->live;
    struct ln_n58_wal_writer *w=p->writer;struct ln_n58_wal_data *d=&m->work->data;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(s->busy&&s->op==LN_N58_WAL_IO_READ&&s->sectors>8u&&!read_run_bound(m->work))return false;
#endif
    return s->opened&&(!s->fenced||retired_read_fault)&&!s->unsafe_latched&&m->epoch==s->epoch&&m->complete&&m->ready&&
        !m->active&&!m->error&&!m->unsafe_latched&&m->phase==LN_N58_WAL_MOUNT_READY&&
        m->source==w->source&&m->source==d->source&&m->source->epoch==s->epoch&&
        !m->source->unsafe_latched&&m->root->epoch==(m->root_admission_epoch?m->root_admission_epoch:s->epoch)&&
        m->root->complete&&!m->root->active&&
        !m->root->error&&!m->root->unsafe_latched&&!m->root->unreadable_mask&&
        m->root->latest_mask==7u&&m->root->latest_pristine_mask==7u&&
        m->root->latest.state.flags==LN_N58_JOURNAL_ROOT_OPEN&&
        m->root->latest.state.phase==LN_N58_JOURNAL_ROOT_STABLE&&
        ln_bytes_equal((const uint8_t *)&s->root,(const uint8_t *)&m->root->latest,sizeof(s->root))&&
        ln_bytes_equal(s->root_sha256,m->root->latest_digest,32)&&
        p->epoch==s->epoch&&p->data==d&&p->complete&&!p->active&&!p->error&&!p->unsafe_latched&&!p->baseline_merged&&
        p->phase==LN_N58_WAL_PUBLISH_DONE&&p->verified_leases==7u&&
        w->frozen&&!w->unsafe_latched&&w->consumed_epoch==s->epoch&&
        d->epoch==s->epoch&&d->complete&&!d->active&&!d->error&&!d->unsafe_latched;
}
static bool current(struct ln_n58_wal_io *s){return current_view(s,false);}
static bool idle_owners(struct ln_n58_wal_io *s){
    return !s->live->writer->active&&!s->mount->source->active&&!s->live->pending_head&&!s->live->head_failed&&
        (s->have_head?s->live->head_owner==&s->transaction[s->slot]:
            !s->live->mutation_started&&!s->live->head_owner&&!s->live->head_generation);
}
bool ln_n58_wal_io_read_fault_idle(struct ln_n58_wal_io *s,uint32_t epoch){
    /* An unmapped READ cannot have started a NAND operation. This observation
     * grants reset only; the normal read/write admission remains fenced. */
    return span(s,sizeof(*s))&&!((uintptr_t)s&7u)&&s->opened&&s->mount&&s->live&&
        s->epoch==epoch&&s->fenced&&!s->busy&&!s->pending&&!s->mutating&&
        s->op==LN_N58_WAL_IO_READ&&s->result.error==LN_N58_WAL_IO_MEDIA&&
        s->result.detail==5u&&s->result.fenced&&!s->result.unsafe_latched&&
        current_view(s,true)&&idle_owners(s);
}
bool ln_n58_wal_io_root_current(struct ln_n58_wal_io *s,
    const struct ln_n58_recovery_root_scan *root,uint32_t epoch){
    return span(s,sizeof(*s))&&!((uintptr_t)s&7u)&&s->opened&&s->mount&&s->live&&
        s->epoch==epoch&&s->mount->epoch==epoch&&s->mount->root==root&&current(s);
}
static void finish(struct ln_n58_wal_io *s,unsigned error,unsigned detail){
    s->result=(struct ln_n58_wal_io_result){.error=error,.detail=detail,.sectors_done=s->completed,
        .fenced=s->fenced,.unsafe_latched=s->unsafe_latched};
    s->busy=false;s->pending=true;
}
static void fence(struct ln_n58_wal_io *s,unsigned detail){
    s->fenced=true;
    s->unsafe_latched=s->unsafe_latched||s->mount->unsafe_latched||s->mount->source->unsafe_latched||
        s->live->unsafe_latched||s->live->writer->unsafe_latched;
    finish(s,s->unsafe_latched?LN_N58_WAL_IO_FENCED:LN_N58_WAL_IO_MEDIA,detail);
}
bool ln_n58_wal_io_open(struct ln_n58_wal_io *s,struct ln_n58_wal_mount *m,
    struct ln_n58_wal_publish *p,struct ln_n58_wal_io_work *w){
    if(!span(s,sizeof(*s))||!span(m,sizeof(*m))||!span(p,sizeof(*p))||!span(w,sizeof(*w))||
       ((uintptr_t)s&7u)||((uintptr_t)m&3u)||((uintptr_t)p&7u)||((uintptr_t)w&31u)||
       s->busy||s->pending||s->unsafe_latched||!m->epoch||m->epoch==UINT32_MAX||
       (s->opened&&m->epoch<=s->epoch)||
       !span(m->root,sizeof(*m->root))||!span(m->source,sizeof(*m->source))||!span(m->work,sizeof(*m->work))||
       !span(p->writer,sizeof(*p->writer))||!span(p->work,sizeof(*p->work))||
       m->root->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
       !separate(s,sizeof(*s),w,sizeof(*w))||!disjoint(m,p,s,sizeof(*s))||!disjoint(m,p,w,sizeof(*w)))return false;
    /* Validate in a local candidate so every refusal preserves the owner. */
    struct ln_n58_wal_io next={.mount=m,.live=p,.work=w,.epoch=m->epoch,.opened=true,.root=m->root->latest};
    for(unsigned n=0;n<32u;n++)next.root_sha256[n]=m->root->latest_digest[n];
    if(!current(&next)||!idle_owners(&next)||!p->writer->idle||!p->writer->program||!m->source->read)return false;
    *s=next;return true;
}
bool ln_n58_wal_io_start(struct ln_n58_wal_io *s,enum ln_n58_wal_io_op op,uint64_t sector,
    unsigned count,uint8_t *buffer,uint32_t now,uint32_t timeout){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->opened||s->busy||s->pending||
       !timeout||timeout>0x7fffffffu||!current(s)||!idle_owners(s))return false;
    if(op==LN_N58_WAL_IO_FLUSH){if(sector||count||buffer)return false;}
    else{
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        const unsigned read_limit=8u*LN_N58_WAL_RUN_PAGES;
#else
        const unsigned read_limit=8u;
#endif
        if((op!=LN_N58_WAL_IO_READ&&op!=LN_N58_WAL_IO_WRITE)||!count||count>(op==LN_N58_WAL_IO_WRITE?8u*LN_N58_WAL_RUN_PAGES:read_limit)||
           (count>8u&&((sector&7u)||(count&7u)))||
           sector>=(uint64_t)s->live->policy.context.media_pages*8u||
           count>(uint64_t)s->live->policy.context.media_pages*8u-sector||
           !separate(buffer,count*512u,s,sizeof(*s))||!separate(buffer,count*512u,s->work,sizeof(*s->work))||
           !disjoint(s->mount,s->live,buffer,count*512u))return false;
        if(op==LN_N58_WAL_IO_WRITE&&!ln_n58_wal_io_write_fits(s,sector,count))return false;
    }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(op==LN_N58_WAL_IO_READ&&count>8u){
        struct ln_n58_wal_mount_work *work=s->mount->work;
        if(!read_run_bound(work))return false;
        work->data_work.read_run.pages=0;
    }
#endif
    s->op=op;s->sector=sector;s->sectors=count;s->buffer=buffer;s->completed=s->slice=s->stop=0;
    s->deadline=now+timeout;s->busy=true;return true;
}
bool ln_n58_wal_io_buffer_available(struct ln_n58_wal_io *s,const void *buffer,unsigned bytes){
    return s&&bytes&&s->opened&&!s->busy&&!s->pending&&current(s)&&idle_owners(s)&&
        separate(buffer,bytes,s,sizeof(*s))&&separate(buffer,bytes,s->work,sizeof(*s->work))&&
        disjoint(s->mount,s->live,buffer,bytes);
}
unsigned ln_n58_wal_io_census_pages(const struct ln_n58_wal_data *d){
    unsigned available=0,blank=0,reserve;uint32_t reserved[3];
    if(!ln_n58_wal_data_merge_reserves(d,reserved,&reserve))return 0;
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_data_allocator_unit(d,n,&u))return 0;
        if(reserved[n>>5]&(1u<<(n&31u)))continue;
        if(d->unreadable[n>>5]&(1u<<(n&31u)))continue;
        unsigned append=d->physical_high_water[n];if(append<u.append)append=u.append;
        if(append>128u)return 0;
        if(!append)blank++;else available+=128u-append;
    }
    if(!blank)return 0;
    available+=(blank-1u)*128u; /* retain a whole evacuation reserve */
    uint32_t sequence=d->overlay.sequence;
    if(sequence>=UINT32_MAX-1u)return 0;
    return available>UINT32_MAX-1u-sequence?UINT32_MAX-1u-sequence:available;
}
unsigned ln_n58_wal_io_data_pages(struct ln_n58_wal_io *s){
    if(!s||s->busy||s->pending||!s->opened||!current(s)||!idle_owners(s))return 0;
    return ln_n58_wal_io_census_pages(s->live->data);
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_io_open_folded(struct ln_n58_wal_io *s,struct ln_n58_wal_mount *m,
    struct ln_n58_wal_publish *p,struct ln_n58_wal_io_work *work,struct ln_n58_wal_baseline *base,unsigned minimum){
    if(!span(m,sizeof(*m))||!span(p,sizeof(*p))||!span(m->work,sizeof(*m->work))||
       !span(p->writer,sizeof(*p->writer))||!span(p->work,sizeof(*p->work))||
       !span(p->snapshot,p->lease.snapshot_bytes)||!span(s,sizeof(*s))||!span(work,sizeof(*work))||
       !span(base,sizeof(*base))||((uintptr_t)base&3u))return false;
    struct ln_n58_wal_mount_work *w=m->work;
    struct ln_n58_wal_data *d=&w->data;
    if(p->parts>=127u||minimum>127u-p->parts||p->data!=d||p->epoch!=m->epoch||
       p->baseline_merged||!p->reclamation_started||p->data_reclamation_started||p->mutation_started||
       p->pending_head||p->head_owner||p->head_failed||p->head_generation||!p->parts||
       !ln_n58_wal_publish_lease_current(p)||p->verified_base[0]!=p->parts||
       p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       d->base!=&w->baseline||d->base->wire!=w->blob||d->base->work!=&w->baseline_work||
       d->entry!=w->index||d->work!=&w->data_work||d->pins!=&w->pins||d->epoch!=m->epoch||
       d->source!=m->source||d->init!=m->init||!d->complete||d->active||d->error||d->unsafe_latched||
       !d->overlay.units||d->overlay.units>80u||d->slots!=128u*d->overlay.units||d->next!=d->slots||
       d->unreadable[0]||d->unreadable[1]||d->unreadable[2]||
       !w->leases.complete||w->leases.epoch!=m->epoch||w->leases.active||w->leases.error||w->leases.unsafe_latched||
       w->leases.result!=LN_N58_WAL_SCAN_SELECTED||!w->heads.complete||w->heads.epoch!=m->epoch||w->heads.active||
       w->heads.error||w->heads.unsafe_latched||w->heads.selected.generation||
       !ln_bytes_equal(p->lease.parent_sha256,w->leases.selected.sha256,32)||
       !ln_bytes_equal(d->base_sha256,w->leases.selected.lease.snapshot_sha256,32)||
       p->lease.snapshot_bytes!=d->base->bytes||p->lease.snapshot_bytes>sizeof(w->blob)||
       d->overlay.wire!=d->base->overlay.wire||!ln_n58_wal_data_inventory_current(d)||
       !ln_n58_wal_matches(d->base->wire,d->base->bytes,d->base_sha256)||
       !ln_n58_wal_matches(d->overlay.wire,d->overlay.bytes,d->overlay_sha256)||
       !ln_n58_wal_matches(p->snapshot,p->lease.snapshot_bytes,p->lease.snapshot_sha256)||
       !disjoint(m,p,base,sizeof(*base))||!separate(base,sizeof(*base),s,sizeof(*s))||
       !separate(base,sizeof(*base),work,sizeof(*work)))return false;

    /* Decode the durable ordinary BASE and compare the complete mapping and
     * every normalized allocator record to the fresh physical census. Keep all
     * physical watermarks, entries, pins, and the reserve count from that census. */
    struct ln_n58_wal_baseline decoded;
    if(!ln_n58_wal_baseline_decode(&p->policy,d->init,d->pins,p->snapshot,p->lease.snapshot_bytes,
            &p->work->baseline,&decoded)||decoded.overlay.units!=d->overlay.units||
       decoded.overlay.sequence!=d->overlay.sequence||!ln_bytes_equal(decoded.mapping_sha256,d->base->mapping_sha256,32))return false;
    struct ln_n58_wal_data next=*d;
    next.base=&decoded;next.overlay=decoded.overlay;
    for(unsigned n=0;n<next.overlay.units;n++){
        struct ln_n58_wal_data_unit expected;
        if(!ln_n58_wal_data_allocator_unit(d,n,&expected)||!ln_n58_wal_state_unit(&next.overlay,n,&next.unit[n])||
           !ln_bytes_equal((const uint8_t *)&next.unit[n],(const uint8_t *)&expected,sizeof(expected))||
           d->physical_high_water[n]>128u)return false;
        next.high_water[n]=expected.append>d->physical_high_water[n]?expected.append:d->physical_high_water[n];
    }
    if(ln_n58_wal_io_census_pages(&next)<minimum)return false;
    __builtin_memcpy(next.base_sha256,p->lease.snapshot_sha256,32);
    ln_n58_wal_seal(next.overlay.wire,next.overlay.bytes,next.overlay_sha256);
    ln_n58_wal_data_inventory_digest(&next,next.inventory_sha256);
    if(!ln_n58_wal_data_inventory_current(&next)||!ln_n58_wal_io_open(s,m,p,work))return false;
    *base=decoded;next.base=base;*d=next;return true;
}
#endif
unsigned ln_n58_wal_io_write_pages(struct ln_n58_wal_io *s){
    if(!s||!s->opened||s->live->parts>=127u||s->live->head_generation>=127u-s->live->parts)return 0;
    unsigned available=ln_n58_wal_io_data_pages(s);
    unsigned room=127u-s->live->parts-s->live->head_generation;
    return room>available?available:room;
}
bool ln_n58_wal_io_write_fits(struct ln_n58_wal_io *s,uint64_t sector,unsigned count){
    if(!s||!s->opened||!count||count>8u*LN_N58_WAL_RUN_PAGES||
       (count>8u&&((sector&7u)||(count&7u))))return false;
    unsigned pages=((unsigned)(sector&7u)+count+7u)/8u;
    unsigned heads=count<=8u?pages:1u;
    return s->live->parts<127u&&s->live->head_generation<=127u-s->live->parts&&
        heads<=127u-s->live->parts-s->live->head_generation&&ln_n58_wal_io_data_pages(s)>=pages;
}
void ln_n58_wal_io_cancel(struct ln_n58_wal_io *s){
    if(s&&s->busy&&!s->stop)s->stop=LN_N58_WAL_IO_CANCELED;
}
void ln_n58_wal_io_poll(struct ln_n58_wal_io *s,uint32_t now){
    if(!s||!s->busy)return;
    if(!current(s)){fence(s,1);return;}
    if(!s->stop&&(int32_t)(now-s->deadline)>=0)s->stop=LN_N58_WAL_IO_TIMEOUT;
    if(s->mutating){
        struct ln_n58_wal_mutate *t=&s->transaction[s->slot];
        if(t->active){
            if(!ln_n58_wal_mutate_step(t,s->epoch)){fence(s,t->error);return;}
            return;
        }
        if(!t->complete||!ln_n58_wal_mutate_adopt(t,&s->mount->work->data)){fence(s,2);return;}
        s->have_head=true;s->mutating=false;s->read_valid=false;s->completed+=s->slice;
        if(s->stop||s->completed==s->sectors)finish(s,s->stop,0);
        return;
    }
    if(!idle_owners(s)){fence(s,3);return;}
    if(s->stop){finish(s,s->stop,0);return;}
    if(s->op==LN_N58_WAL_IO_FLUSH){
        struct ln_n58_wal_writer *w=s->live->writer;struct ln_n58_recovery_source *source=s->mount->source;
        w->active=source->active=true;
        enum ln_n58_recovery_read_result result=w->idle(source->context);
        if(!current(s)||!w->active||!source->active||result!=LN_N58_RECOVERY_READ_IDLE){
            if(result!=LN_N58_RECOVERY_READ_FAILED||!w->active||!source->active){
                s->unsafe_latched=w->unsafe_latched=source->unsafe_latched=true;
            }
            s->live->head_failed=true;w->active=source->active=false;fence(s,4);return;
        }
        w->active=source->active=false;finish(s,LN_N58_WAL_IO_OK,0);return;
    }
    uint64_t sector=s->sector+s->completed;
    unsigned count=8u-(unsigned)(sector&7u),remaining=s->sectors-s->completed;
    if(count>remaining)count=remaining;
    if(s->op==LN_N58_WAL_IO_READ){
        uint32_t page=(uint32_t)(sector/8u),sequence=s->mount->work->data.overlay.sequence;
        if(!s->read_valid||s->read_page!=page||s->read_sequence!=sequence){
            s->read_valid=false;
            struct ln_n58_wal_data *data=&s->mount->work->data;
            bool verified;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
            if(s->sectors>8u)
                verified=ln_n58_wal_data_read_run4096(data,s->epoch,(uint32_t)(s->sector/8u),
                                                     s->sectors/8u,page,s->work->read);
            else
#endif
                verified=ln_n58_wal_data_read4096(data,s->epoch,page,s->work->read);
            if(!verified||!current(s)){
                fence(s,5);return;
            }
            s->read_page=page;s->read_sequence=sequence;s->read_valid=true;
        }
        __builtin_memcpy(s->buffer+s->completed*512u,s->work->read+(sector&7u)*512u,count*512u);
        s->completed+=count;if(s->completed==s->sectors)finish(s,LN_N58_WAL_IO_OK,0);return;
    }
    unsigned slot=s->have_head?s->slot^1u:0u;
    struct ln_n58_wal_mutate *t=&s->transaction[slot];
    bool accepted;
    if(!(sector&7u)&&remaining>=16u){
        count=remaining>8u*LN_N58_WAL_RUN_PAGES?8u*LN_N58_WAL_RUN_PAGES:remaining;count&=~7u;
        accepted=s->have_head?
            ln_n58_wal_mutate_continue_many(t,&s->transaction[s->slot],(uint32_t)(sector/8u),
                s->buffer+s->completed*512u,count/8u,&s->work->transaction[slot]):
            ln_n58_wal_mutate_begin_many(t,s->live,(uint32_t)(sector/8u),
                s->buffer+s->completed*512u,count/8u,&s->work->transaction[slot]);
    }else accepted=s->have_head?
        ln_n58_wal_mutate_continue512(t,&s->transaction[s->slot],&s->mount->work->data,sector,count,
            s->buffer+s->completed*512u,s->work->payload[slot],&s->work->transaction[slot]):
        ln_n58_wal_mutate_begin512(t,s->live,&s->mount->work->data,sector,count,
            s->buffer+s->completed*512u,s->work->payload[slot],&s->work->transaction[slot]);
    if(!accepted){fence(s,6);return;}
    s->slot=slot;s->slice=count;s->mutating=true;
}
bool ln_n58_wal_io_take(struct ln_n58_wal_io *s,struct ln_n58_wal_io_result *out){
    if(!s||!s->pending||!span(out,sizeof(*out))||
       !separate(out,sizeof(*out),s,sizeof(*s))||!separate(out,sizeof(*out),s->work,sizeof(*s->work))||
       !disjoint(s->mount,s->live,out,sizeof(*out)))return false;
    *out=s->result;s->pending=false;s->buffer=0;return true;
}
static bool digest_matches(const uint8_t *bytes,unsigned size,const uint8_t expected[32]){
    struct ln_sha256 hash;uint8_t actual[32];
    ln_sha256_init(&hash);ln_sha256_update(&hash,bytes,size);ln_sha256_finish(&hash,actual);
    return ln_bytes_equal(actual,expected,32);
}
static bool reclaimed(const struct ln_n58_wal_reclaim *r,const struct ln_n58_wal_publish *p,bool data){
    if(!r||r->live!=p||r->epoch!=p->epoch||r->data_mode!=data||r->active||!r->complete||
       r->error||r->unsafe_latched||r->phase!=LN_N58_WAL_RECLAIM_DONE||r->victim!=r->units||
       r->units!=(data?p->data->overlay.units:p->policy.units))return false;
    unsigned count=0;
    for(unsigned unit=0;unit<r->units;unit++)count+=(r->victims[unit>>5]>>(unit&31u))&1u;
    return count==r->erased&&count==r->verified;
}
/* Remove only the older physical copies that passed erase + every FF read +
 * final idle. Retired and unreadable domains retain even merely orphaned
 * identities. Compact array indices so repeated renewals have no RAM limit. */
static bool checkpoint_leases(struct ln_n58_wal_scan *s,const struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_reclaim *r,uint32_t next){
    uint64_t expected;
    if(!ln_n58_wal_scan_next_lease(s,p->epoch,&expected)||expected!=p->lease.number||
       !ln_bytes_equal(p->lease.parent_sha256,s->selected.sha256,32)||s->count>s->policy.units||
       !ln_bytes_equal((const uint8_t *)&s->policy,(const uint8_t *)&p->policy,sizeof(p->policy)))return false;
    for(unsigned unit=0;unit<s->policy.units;unit++){
        uint32_t bit=1u<<(unit&31u);
        const struct ln_n58_wal_unit *tuple=&p->policy.unit[unit];
        bool member=unit==p->lease.members[0]||unit==p->lease.members[1]||unit==p->lease.members[2];
        bool victim=!member&&s->high_water[unit]&&!(s->unreadable[unit>>5]&bit)&&
            !(p->lease.retired[unit>>3]&(1u<<(unit&7u)));
        if(r->tuple[unit].ce!=tuple->ce||r->tuple[unit].block!=tuple->block||
           victim!=((r->victims[unit>>5]&bit)!=0))return false;
        if(victim){
            if(ln_n58_recovery_pins_protected(p->data->pins,tuple->ce,(uint32_t)tuple->block*128u))return false;
            s->high_water[unit]=s->unit_identity[unit]=0;s->damaged[unit>>5]&=~bit;
        }
    }
    unsigned kept=0;
    for(unsigned n=0;n<s->count;n++){
        struct ln_n58_wal_identity id=s->identity[n];
        for(unsigned m=0;m<3;m++)if(id.members&(1u<<m)){
            unsigned unit=id.lease.members[m];
            if(unit>=s->policy.units)return false;
            if(r->victims[unit>>5]&(1u<<(unit&31u))){
                id.members&=~(1u<<m);id.pristine&=~(1u<<m);id.location[m]=0;
            }else{
                if(s->unit_identity[unit]!=n+1u)return false;
                s->unit_identity[unit]=kept+1u;
            }
        }
        if(id.members)s->identity[kept++]=id;
    }
    if(kept>=s->policy.units)return false;
    s->selected=(struct ln_n58_wal_identity){.lease=p->lease,.members=7u,.pristine=7u};
    for(unsigned n=0;n<32;n++)s->selected.sha256[n]=p->lease_sha256[n];
    for(unsigned m=0;m<3;m++){
        unsigned unit=p->lease.members[m];
        if(unit>=s->policy.units||p->verified_base[m]!=p->parts||s->high_water[unit]||s->unit_identity[unit]||
           (r->victims[unit>>5]&(1u<<(unit&31u)))||(p->lease.retired[unit>>3]&(1u<<(unit&7u))))return false;
        s->selected.location[m]=p->parts+1u;s->unit_identity[unit]=kept+1u;
        s->high_water[unit]=p->parts+1u+p->head_generation;
    }
    s->identity[kept]=s->selected;s->count=kept+1u;s->maximum_any=p->lease.number;s->epoch=next;
    return true;
}
#ifdef LN_N58_OS_PUBLICATION_SOURCE
/* The raw owner has matched its complete DATA mutation ledger to the erase
 * receipts. Keep the durable merged BASE untouched. A later ordinary HEAD or
 * group BASE can now publish the independently observed allocator frontiers. */
bool ln_n58_wal_io_group_settle(struct ln_n58_wal_io *s,const struct ln_n58_wal_reclaim *meta,
    const struct ln_n58_wal_reclaim *data,const struct ln_n58_wal_baseline *folded){
    if(!s||!s->opened||s->busy||s->pending||s->mutating||s->have_head||!current(s)||!idle_owners(s))return false;
    struct ln_n58_wal_publish *p=s->live;struct ln_n58_wal_mount_work *w=s->mount->work;
    struct ln_n58_wal_data *d=&w->data;
    if(!p->adopted_merge||p->allocator_epoch||p->reclaim_corrected_members||!p->reclamation_started||
       !p->parts||p->verified_base[0]!=p->parts||p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       !d->overlay.units||d->overlay.units>80u||d->slots!=128u*d->overlay.units||
       !ln_n58_wal_publish_lease_current(p)||!reclaimed(meta,p,false)||meta->paused||
       (p->data_reclamation_started&&(!reclaimed(data,p,true)||data->paused))||
       !folded||d->base!=folded||folded->policy!=&p->policy||folded->work!=&p->work->baseline||
       folded->wire!=p->snapshot||folded->bytes!=p->lease.snapshot_bytes||d->overlay.wire!=folded->overlay.wire||
       d->overlay.bytes!=folded->overlay.bytes||d->entry!=w->index||d->work!=&w->data_work||
       d->pins!=&w->pins||d->init!=s->mount->init||d->next!=d->slots||
       d->unreadable[0]||d->unreadable[1]||d->unreadable[2]||
       !ln_bytes_equal(d->base_sha256,p->lease.snapshot_sha256,32)||
       !digest_matches(p->snapshot,folded->bytes,d->base_sha256)||
       !digest_matches(d->overlay.wire,d->overlay.bytes,d->overlay_sha256)||!ln_n58_wal_data_inventory_current(d))return false;
    uint32_t blank[3]={0};
    for(unsigned n=0;n<d->overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_state_unit(&d->overlay,n,&u)||!ln_bytes_equal((const uint8_t *)&u,
           (const uint8_t *)(d->unit+n),sizeof(u))||d->physical_high_water[n]>128u)return false;
        bool empty=true;for(unsigned i=0;i<sizeof(u.committed);i++)if(u.committed[i])empty=false;
        if(p->data_reclamation_started){
            bool erased=(data->victims[n/32u]&(1u<<(n%32u)))!=0;
            if(data->tuple[n].ce!=u.ce||data->tuple[n].block!=u.block||
               erased!=(empty&&d->physical_high_water[n]!=0)||
               (erased&&ln_n58_recovery_pins_protected(d->pins,u.ce,(uint32_t)u.block*128u)))return false;
            if(erased)blank[n/32u]|=1u<<(n%32u);
        }
        if(empty&&!d->physical_high_water[n])blank[n/32u]|=1u<<(n%32u);
    }
    for(unsigned n=0;n<d->overlay.units;n++)if(blank[n/32u]&(1u<<(n%32u))){
        d->physical_high_water[n]=0;d->high_water[n]=0;
    }
    ln_n58_wal_data_inventory_digest(d,d->inventory_sha256);
    p->allocator_epoch=p->epoch;return true;
}
#endif
static bool checkpoint(struct ln_n58_wal_io *s,const struct ln_n58_wal_reclaim *meta,
    const struct ln_n58_wal_reclaim *data,uint32_t next,const struct ln_n58_wal_baseline *folded,bool verified_reclaim){
    if(!s||!s->opened||s->busy||s->pending||s->mutating||(!s->have_head&&!folded)||s->slot>1u||
       !current(s)||!idle_owners(s)||next==UINT32_MAX||next<=s->epoch||next!=s->epoch+1u)return false;
    struct ln_n58_wal_publish *p=s->live;struct ln_n58_wal_mount *m=s->mount;
    struct ln_n58_wal_mount_work *w=m->work;struct ln_n58_wal_data *d=&w->data;
    const struct ln_n58_wal_mutate *t=&s->transaction[s->slot];
    bool settled=false;
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    settled=p->adopted_merge&&p->allocator_epoch==p->epoch;
#endif
    if(!p->parts||p->parts!=ln_n58_wal_snapshot_parts(p->lease.snapshot_bytes)||
       p->parts+p->head_generation>=128u||!p->reclamation_started||
       !reclaimed(meta,p,false)||(p->data_reclamation_started&&(!reclaimed(data,p,true)||(data->erased&&!verified_reclaim&&!settled)))||
       d->entry!=w->index||d->work!=&w->data_work||d->pins!=&w->pins||
       d->init!=m->init||d->next!=d->slots||!d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||
       d->slots!=d->overlay.units*128u||!digest_matches(p->snapshot,p->lease.snapshot_bytes,p->lease.snapshot_sha256)||
       !ln_bytes_equal(p->lease.snapshot_sha256,d->base_sha256,32)||
       !digest_matches(d->overlay.wire,d->overlay.bytes,d->overlay_sha256))return false;
    uint8_t inventory[32];ln_n58_wal_data_inventory_digest(d,inventory);
    if(!ln_bytes_equal(inventory,d->inventory_sha256,32))return false;
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    if(verified_reclaim){
        if(!folded||s->have_head||!p->adopted_merge||!p->data_reclamation_started||data->paused||
           d->unreadable[0]||d->unreadable[1]||d->unreadable[2])return false;
        for(unsigned n=0;n<d->overlay.units;n++){
            const struct ln_n58_wal_data_unit *u=d->unit+n;
            bool empty=true;for(unsigned j=0;j<sizeof(u->committed);j++)if(u->committed[j])empty=false;
            bool erased=(data->victims[n/32u]&(1u<<(n%32u)))!=0;
            if(data->tuple[n].ce!=u->ce||data->tuple[n].block!=u->block||
               erased!=(empty&&d->physical_high_water[n]!=0)||
               (erased&&ln_n58_recovery_pins_protected(d->pins,u->ce,(uint32_t)u->block*128u)))return false;
        }
    }
#endif
    struct ln_n58_wal_head head={0};
    if(s->have_head){
        if(!p->head_generation||!t->complete||!t->adopted||t->active||t->error||t->unsafe_latched||t->verified!=7u||
           t->phase!=LN_N58_WAL_PUBLISH_DONE||t->live!=p||t->epoch!=s->epoch||t->generation!=p->head_generation||
           t->work!=&s->work->transaction[s->slot]||d->base!=&t->base||d->base->wire!=p->snapshot||
           d->overlay.wire!=t->work->body||!digest_matches(t->work->head,4096,p->head_sha256)||
           !ln_bytes_equal(p->head_sha256,t->head_sha256,32)||!digest_matches(t->work->lease,4096,p->lease_sha256)||
           !ln_n58_wal_head_decode(&p->policy,t->work->lease,t->work->head,&head)||
           head.generation!=t->generation||head.body_bytes!=d->overlay.bytes||
           !ln_bytes_equal(head.parent_sha256,t->previous_sha256,32)||
           !ln_bytes_equal(t->work->head+256,d->overlay.wire,head.body_bytes))return false;
    }else if(d->base!=folded||folded->wire!=p->snapshot||folded->work!=&p->work->baseline||
       d->overlay.wire!=folded->overlay.wire||d->overlay.bytes!=folded->overlay.bytes)return false;
    /* The mount blob and HEAD are disjoint from the publication and current
     * transaction. Source, index, true physical watermarks and reserves stay
     * owned throughout; the next open may recycle both transaction slots. */
    if(!separate(w->blob,sizeof(w->blob),p->snapshot,p->lease.snapshot_bytes))return false;
    /* The original BASE/HEAD scans may have discovered an unreadable unit
     * after the original lease inventory. It was retired by this publisher. */
    for(unsigned n=0;n<3;n++)w->leases.unreadable[n]|=w->heads.unreadable[n];
    if(!checkpoint_leases(&w->leases,p,meta,next)||
       !ln_n58_wal_snapshot_begin(&w->snapshot,&w->leases,next,w->blob,p->lease.snapshot_bytes))return false;
    for(unsigned i=0;i<p->lease.snapshot_bytes;i++)w->blob[i]=p->snapshot[i];
    for(unsigned part=0;part<p->parts;part++){
        uint32_t bit=1u<<(part&31u);unsigned word=part>>5;
        w->snapshot.union_parts[word]|=bit;
        for(unsigned copy=0;copy<3;copy++){
            w->snapshot.parts_seen[copy][word]|=bit;w->snapshot.pristine[copy][word]|=bit;
        }
    }
    w->snapshot.next=3u*p->parts;
    if(!ln_n58_wal_snapshot_finish(&w->snapshot,next)||
       !ln_n58_wal_heads_begin(&w->heads,&w->leases,&w->snapshot,next,w->head))return false;
    if(s->have_head){
        for(unsigned i=0;i<4096;i++)w->head[i]=t->work->head[i];
        for(unsigned i=0;i<32;i++)w->heads.head_sha256[i]=p->head_sha256[i];
        w->heads.selected=head;w->heads.members=w->heads.pristine=7u;
    }
    w->heads.next=384u;
    for(unsigned i=0;i<3;i++)w->heads.high_water[i]=w->leases.high_water[p->lease.members[i]];
    if(!ln_n58_wal_heads_finish(&w->heads,next)||
       !ln_n58_wal_baseline_decode(&w->policy,m->init,&w->pins,w->blob,p->lease.snapshot_bytes,
           &w->baseline_work,&w->baseline))return false;
    struct ln_n58_wal_state_view overlay=w->baseline.overlay;
    if((s->have_head&&!ln_n58_wal_baseline_overlay(&w->baseline,&w->pins,w->head+256,head.body_bytes,&overlay))||
       overlay.sequence!=d->overlay.sequence||overlay.units!=d->overlay.units)return false;
    unsigned committed=0;
    for(unsigned u=0;u<overlay.units;u++){
        struct ln_n58_wal_data_unit unit;
        if(!ln_n58_wal_state_unit(&overlay,u,&unit)||!ln_bytes_equal((const uint8_t *)&unit,
            (const uint8_t *)&d->unit[u],sizeof(unit))||d->physical_high_water[u]>128u)return false;
        for(unsigned page=0;page<128u;page++){
            const struct ln_n58_wal_data_entry *e=&d->entry[u*128u+page];
            bool member=(unit.committed[page>>3]&(1u<<(page&7u)))!=0;
            if(member!=(e->lpn!=UINT32_MAX))return false;
            if(member){
                if(page>=d->physical_high_water[u]||e->sequence<=d->minimum||e->sequence>overlay.sequence||
                   e->lpn<p->policy.context.media_first_page||
                   e->lpn-p->policy.context.media_first_page>=p->policy.context.media_pages)return false;
                committed++;
            }
        }
    }
    if(committed!=d->committed)return false;
    d->base=&w->baseline;d->overlay=overlay;d->epoch=next;
    if(verified_reclaim){
        /* The raw owner matched each erase, all 128 FF reads and final idle.
         * Keep the durable append frontier until the next all-three BASE. */
        for(unsigned n=0;n<d->overlay.units;n++)if(data->victims[n/32u]&(1u<<(n%32u))){
            d->physical_high_water[n]=0;d->high_water[n]=d->unit[n].append;
        }
        ln_n58_wal_data_inventory_digest(d,d->inventory_sha256);
    }
    m->root_admission_epoch=m->root->epoch;m->epoch=next;
    return true;
}
bool ln_n58_wal_io_checkpoint(struct ln_n58_wal_io *s,const struct ln_n58_wal_reclaim *meta,
    const struct ln_n58_wal_reclaim *data,uint32_t next){
    return checkpoint(s,meta,data,next,0,false);
}
#ifdef LN_N58_OS_PUBLICATION_SOURCE
bool ln_n58_wal_io_group_checkpoint(struct ln_n58_wal_io *s,const struct ln_n58_wal_reclaim *meta,
    const struct ln_n58_wal_reclaim *data,uint32_t next,const struct ln_n58_wal_baseline *folded,bool verified_reclaim){
    return folded&&checkpoint(s,meta,data,next,folded,verified_reclaim);
}
#endif
