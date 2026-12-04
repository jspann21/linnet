#include "native_root_rebuild.h"
#include "boot_page.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool all(const uint8_t *p,unsigned n,unsigned v){for(unsigned j=0;j<n;j++)if(p[j]!=v)return false;return true;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static struct ln_n58_recovery_source *source(const struct ln_n58_root_rebuild *s){
    return s->closed?s->closed->source:s->mount->source;
}
static const struct ln_n58_recovery_root_scan *head(const struct ln_n58_root_rebuild *s){
    return s->closed?&s->closed->region->scan:s->mount->root;
}
static bool current(const struct ln_n58_root_rebuild *s){
    const struct ln_n58_wal_writer *w=s->writer;
    return s->started&&!s->unsafe_latched&&w->active&&w->frozen&&!w->unsafe_latched&&
        w->consumed_epoch==s->epoch&&w->source==source(s)&&w->source->epoch==s->epoch&&
        w->source->active&&!w->source->unsafe_latched;
}
static bool fail(struct ln_n58_root_rebuild *s,unsigned error,bool uncertain){
    if(!s->error)s->error=error;s->active=s->complete=false;s->phase=LN_N58_ROOT_REBUILD_FAILED;
    if(uncertain||!current(s))s->unsafe_latched=s->writer->unsafe_latched=s->writer->source->unsafe_latched=true;
    else s->writer->frozen=s->writer->active=s->writer->source->active=false;
    return false;
}
static bool observed(struct ln_n58_root_rebuild *s,enum ln_n58_recovery_read_result result){
    if(!current(s))return fail(s,1,true);
    if(result==LN_N58_RECOVERY_READ_IDLE)return true;
    return fail(s,2,result!=LN_N58_RECOVERY_READ_FAILED);
}
static bool prefix_current(struct ln_n58_root_rebuild *s){
    uint8_t sha[32];digest(s->prefix,s->prefix_bytes,sha);return equal(sha,s->apple_sha256,32);
}
static bool root_current(struct ln_n58_root_rebuild *s){
    uint8_t sha[32];digest(s->work->root,4096,sha);
    if(!equal(sha,s->root_sha256,32)||!equal(head(s)->latest_digest,s->root_sha256,32))return false;
    if(s->closed){
        unsigned mask=7u&~(1u<<s->victim);
        return ln_n58_closed_root_current(s->closed,mask,1u|(mask<<1),&s->work->closed_proof);
    }
    return
        ln_n58_recovery_map_validate(&s->maps->policy,s->maps->table,s->maps->reference.bytes,s->maps->reference.sha256)&&
        ln_n58_context_validate(&s->context->policy,s->context->table,s->context->sha256);
}
bool ln_n58_root_rebuild_begin(struct ln_n58_root_rebuild *s,const struct ln_n58_recovery_installation *i,
    struct ln_n58_wal_mount *m,const struct ln_n58_recovery_region *r,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *context,struct ln_n58_wal_writer *writer,uint8_t *prefix,unsigned capacity,
    struct ln_n58_root_rebuild_work *w,uint32_t now,uint32_t timeout){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||s->started||!span(i,sizeof(*i))||!span(m,sizeof(*m))||
       !span(m->source,sizeof(*m->source))||!span(m->work,sizeof(*m->work))||!span(r,sizeof(*r))||
       !span(maps,sizeof(*maps))||!span(context,sizeof(*context))||!span(writer,sizeof(*writer))||
       ((uintptr_t)w&31u)||!capacity||capacity>0x25200u||!timeout||timeout>0x7fffffffu||
       writer->source!=m->source||writer->active||writer->unsafe_latched||!writer->frozen||
       writer->consumed_epoch>=m->epoch||!writer->program||!writer->erase||!writer->idle)return false;
    const void *mut[]={s,w,prefix,writer};const unsigned sizes[]={sizeof(*s),sizeof(*w),capacity,sizeof(*writer)};
    const void *in[]={i,m,m->source,m->work,r,maps,maps->table,context,context->table};
    const unsigned bytes[]={sizeof(*i),sizeof(*m),sizeof(*m->source),sizeof(*m->work),sizeof(*r),sizeof(*maps),maps->reference.bytes,sizeof(*context),4096};
    for(unsigned a=0;a<4;a++){
        for(unsigned b=0;b<a;b++)if(!separate(mut[a],sizes[a],mut[b],sizes[b]))return false;
        for(unsigned b=0;b<9;b++)if(!separate(mut[a],sizes[a],in[b],bytes[b]))return false;
    }
    const struct ln_n58_recovery_root_scan *h=&r->scan;
    if(m->root!=h||m->map!=maps->table||m->init!=context->table||!r->complete||r->active||r->error||
       r->unsafe_latched||r->epoch!=m->epoch||r->next!=512u||r->unreadable||r->primary_tail_bad||
       !ln_n58_recovery_installation_matches(i,&h->latest)||!ln_n58_wal_mount_root_gc_recovery(m,m->epoch)||
       capacity<h->latest.state.apple_bytes)return false;
    unsigned victim=h->latest.state.victim,mask=7u&~(1u<<victim),required=1u|(mask<<1);
    if((h->latest_mask&mask)!=mask||(h->latest_pristine_mask&mask)!=mask||
       (r->prefix_good&required)!=required||(r->prefix_bad&required)||
       !ln_n58_recovery_scan_matches(maps,h,&h->latest,mask)||
       !ln_n58_context_scan_matches(context,h,&h->latest,mask))return false;
    for(unsigned role=0;role<4;role++)if((required&(1u<<role))&&r->prefix_corrected[role])return false;
    unsigned rows=(h->latest.state.apple_bytes+1535u)/1536u;
    if(h->capacity!=128u-rows||rows+h->latest.map.fragments+4u>128u||
       !ln_n58_context_capacity(h->capacity,1u,h->latest.map.fragments)||
       !ln_n58_recovery_root_encode(&h->latest,w->root,w->projection))return false;
    uint8_t sha[32];digest(w->root,4096,sha);if(!equal(sha,h->latest_digest,32))return false;
    w->audit=(struct ln_n58_recovery_checkpoint){0};
    if(!ln_n58_recovery_checkpoint_begin(&w->audit,h,m->epoch,maps->table,maps->reference.bytes,context->table,1u))return false;
    *s=(struct ln_n58_root_rebuild){.mount=m,.region=r,.maps=maps,.context=context,.writer=writer,.work=w,.prefix=prefix,
        .epoch=m->epoch,.deadline=now+timeout,.victim=victim,.ce=h->latest.state.anchor_bank[victim],
        .prefix_bytes=h->latest.state.apple_bytes,.prefix_rows=rows,.total_rows=rows+h->latest.map.fragments+4u,
        .physical_bytes=h->latest.state.physical_bytes,.phase=LN_N58_ROOT_REBUILD_CACHE,
        .started=true,.active=true,.all_erased=true};
    for(unsigned n=0;n<32;n++){s->root_sha256[n]=h->latest_digest[n];s->apple_sha256[n]=h->latest.state.apple_sha256[n];}
    unsigned selected=0;for(unsigned member=0;member<3;member++)if(member!=victim)s->source_ce[selected++]=h->latest.state.anchor_bank[member];
    writer->consumed_epoch=m->epoch;writer->active=writer->source->active=true;return true;
}
bool ln_n58_root_rebuild_closed_begin(struct ln_n58_root_rebuild *s,
    const struct ln_n58_closed_root_authority *a,struct ln_n58_wal_writer *writer,
    uint8_t *prefix,unsigned capacity,struct ln_n58_root_rebuild_work *w,uint32_t now,uint32_t timeout){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||s->started||!span(a,sizeof(*a))||
       !span(a->source,sizeof(*a->source))||!span(a->region,sizeof(*a->region))||
       !span(writer,sizeof(*writer))||((uintptr_t)w&31u)||!capacity||capacity>0x25200u||
       !timeout||timeout>0x7fffffffu||writer->source!=a->source||writer->active||
       writer->unsafe_latched||!writer->frozen||writer->consumed_epoch>=a->epoch||
       !writer->program||!writer->erase||!writer->idle)return false;
    const void *mut[]={s,w,prefix,writer};
    const unsigned sizes[]={sizeof(*s),sizeof(*w),capacity,sizeof(*writer)};
    const void *in[]={a,a->source,a->installation,a->region};
    const unsigned bytes[]={sizeof(*a),sizeof(*a->source),sizeof(*a->installation),sizeof(*a->region)};
    for(unsigned n=0;n<4;n++){
        for(unsigned j=0;j<n;j++)if(!separate(mut[n],sizes[n],mut[j],sizes[j]))return false;
        for(unsigned j=0;j<4;j++)if(!separate(mut[n],sizes[n],in[j],bytes[j]))return false;
    }
    const struct ln_n58_recovery_root_scan *h=&a->region->scan;
    unsigned victim=h->latest.state.victim;
    if(h->latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT||victim>=3u||
       a->source->active||capacity<h->latest.state.apple_bytes)return false;
    unsigned mask=7u&~(1u<<victim);
    if(!ln_n58_closed_root_current(a,mask,1u|(mask<<1),&w->closed_proof))return false;
    unsigned rows=(h->latest.state.apple_bytes+1535u)/1536u;
    if(h->capacity!=128u-rows||rows>=128u||
       !ln_n58_recovery_root_encode(&h->latest,w->root,w->projection))return false;
    w->audit=(struct ln_n58_recovery_checkpoint){0};
    if(!ln_n58_recovery_checkpoint_begin(&w->audit,h,a->epoch,0,0,0,1u))return false;
    *s=(struct ln_n58_root_rebuild){.closed=a,.region=a->region,.writer=writer,.work=w,.prefix=prefix,
        .epoch=a->epoch,.deadline=now+timeout,.victim=victim,.ce=h->latest.state.anchor_bank[victim],
        .prefix_bytes=h->latest.state.apple_bytes,.prefix_rows=rows,.total_rows=rows+1u,
        .physical_bytes=h->latest.state.physical_bytes,.phase=LN_N58_ROOT_REBUILD_CACHE,
        .started=true,.active=true,.all_erased=true};
    for(unsigned n=0;n<32;n++){s->root_sha256[n]=h->latest_digest[n];s->apple_sha256[n]=h->latest.state.apple_sha256[n];}
    unsigned selected=0;
    for(unsigned n=0;n<3;n++)if(n!=victim)s->source_ce[selected++]=h->latest.state.anchor_bank[n];
    writer->consumed_epoch=a->epoch;writer->active=writer->source->active=true;return true;
}
void ln_n58_root_rebuild_cancel(struct ln_n58_root_rebuild *s){if(s&&s->active)s->canceled=true;}
static bool prepare(struct ln_n58_root_rebuild *s){
    if(!root_current(s)||!prefix_current(s)||s->row>=s->total_rows)return fail(s,3,false);
    unsigned n=s->row-s->prefix_rows;
    if(s->row<s->prefix_rows){
        unsigned offset=s->row*1536u,count=s->prefix_bytes-offset;if(count>1536u)count=1536u;
        for(unsigned j=0;j<1536;j++)s->work->logical[j]=j<count?s->prefix[offset+j]:0;
    }else if(!s->closed&&n<s->maps->reference.fragments){
        if(!ln_n58_recovery_frame_encode(&s->maps->policy,s->maps->table,s->maps->reference.bytes,s->victim,n,s->work->logical))return fail(s,3,false);
    }else if(!s->closed&&n<s->maps->reference.fragments+3u){
        if(!ln_n58_context_frame_encode(&s->context->policy,s->context->table,s->victim,n-s->maps->reference.fragments,s->work->logical))return fail(s,3,false);
    }else if(!ln_n58_recovery_root_frame_encode(s->work->root,s->victim,s->work->logical,s->work->projection))return fail(s,3,false);
    if(!ln_n58_boot_page_encode(s->work->logical,s->work->encoded,s->physical_bytes))return fail(s,3,false);
    digest(s->work->encoded,s->physical_bytes,s->encoded_sha256);s->phase=LN_N58_ROOT_REBUILD_EMPTY;return true;
}
bool ln_n58_root_rebuild_poll(struct ln_n58_root_rebuild *s,uint32_t now){
    if(!s||!s->started||s->phase==LN_N58_ROOT_REBUILD_FAILED)return false;
    if(s->complete)return s->phase==LN_N58_ROOT_REBUILD_DONE&&!s->error&&!s->unsafe_latched;
    if(!current(s))return fail(s,1,true);
    if(s->canceled||(int32_t)(now-s->deadline)>=0)return fail(s,s->canceled?4u:5u,false);
    struct ln_n58_wal_writer *io=s->writer;struct ln_n58_root_rebuild_work *w=s->work;
    if(s->phase==LN_N58_ROOT_REBUILD_CACHE){
        if(!observed(s,io->source->read(io->source->context,s->source_ce[s->cache_pass],s->cache_row,w->raw,s->physical_bytes)))return false;
        if(ln_n58_boot_page_decode(w->raw,s->physical_bytes,true,w->logical)!=0)return fail(s,6,false);
        unsigned offset=s->cache_row*1536u,count=s->prefix_bytes-offset;if(count>1536u)count=1536u;
        if(!all(w->logical+count,1536u-count,0))return fail(s,6,false);
        if(!s->cache_pass){for(unsigned j=0;j<count;j++)s->prefix[offset+j]=w->logical[j];s->cache_pass=1;}
        else{
            if(!equal(s->prefix+offset,w->logical,count))return fail(s,6,false);
            s->cache_pass=0;s->cache_row++;
            if(s->cache_row==s->prefix_rows){
                if(!prefix_current(s))return fail(s,6,false);
                s->row=0;s->phase=LN_N58_ROOT_REBUILD_PROBE;
            }
        }
        return true;
    }
    if(s->phase==LN_N58_ROOT_REBUILD_PROBE||s->phase==LN_N58_ROOT_REBUILD_ERASE_VERIFY){
        if(!observed(s,io->source->read(io->source->context,s->ce,s->row,w->raw,s->physical_bytes)))return false;
        bool blank=all(w->raw,s->physical_bytes,255);
        if(s->phase==LN_N58_ROOT_REBUILD_ERASE_VERIFY&&!blank)return fail(s,7,false);
        if(!blank)s->all_erased=false;
        if(s->phase==LN_N58_ROOT_REBUILD_PROBE&&s->row>=s->prefix_rows&&!s->audit_invalid){
            int bits=blank?-1:ln_n58_boot_page_decode(w->raw,s->physical_bytes,true,w->logical);
            enum ln_n58_checkpoint_page kind=blank?LN_N58_CHECKPOINT_RAW_FF:bits<0?LN_N58_CHECKPOINT_TORN:
                bits?LN_N58_CHECKPOINT_CORRECTED:LN_N58_CHECKPOINT_PRISTINE;
            if(!ln_n58_recovery_checkpoint_page(&w->audit,s->epoch,s->row-s->prefix_rows,kind,w->logical,w->projection,w->fragment))s->audit_invalid=true;
        }
        if(++s->row==128u){
            bool probe=s->phase==LN_N58_ROOT_REBUILD_PROBE;
            if(probe&&!s->audit_invalid&&ln_n58_recovery_checkpoint_finish(&w->audit,s->epoch)&&
               s->region->prefix_good==15u&&!s->region->prefix_bad&&!s->region->prefix_corrected[s->victim+1u]&&
               w->audit.high_water==s->region->scan.high_water[s->victim]&&
               w->audit.checkpoint_page==s->region->scan.latest_page[s->victim]){
                s->skipped=true;s->phase=LN_N58_ROOT_REBUILD_IDLE;
            }else{s->row=0;s->phase=probe&&!s->all_erased?LN_N58_ROOT_REBUILD_ERASE:LN_N58_ROOT_REBUILD_PREPARE;}
        }
        return true;
    }
    if(s->phase==LN_N58_ROOT_REBUILD_ERASE){
        if(!root_current(s)||!prefix_current(s))return fail(s,3,false);
        if(!observed(s,io->erase(io->source->context,s->ce,0)))return false;
        s->row=0;s->phase=LN_N58_ROOT_REBUILD_ERASE_VERIFY;return true;
    }
    if(s->phase==LN_N58_ROOT_REBUILD_PREPARE)return prepare(s);
    if(s->phase==LN_N58_ROOT_REBUILD_EMPTY){
        if(!observed(s,io->source->read(io->source->context,s->ce,s->row,w->raw,s->physical_bytes)))return false;
        if(!all(w->raw,s->physical_bytes,255))return fail(s,7,false);
        s->phase=LN_N58_ROOT_REBUILD_PROGRAM;return true;
    }
    if(s->phase==LN_N58_ROOT_REBUILD_PROGRAM||s->phase==LN_N58_ROOT_REBUILD_VERIFY||s->phase==LN_N58_ROOT_REBUILD_REVERIFY){
        uint8_t sha[32];digest(w->encoded,s->physical_bytes,sha);if(!equal(sha,s->encoded_sha256,32))return fail(s,3,false);
        if(s->phase==LN_N58_ROOT_REBUILD_PROGRAM){
            if(!observed(s,io->program(io->source->context,s->ce,s->row,w->encoded,s->physical_bytes)))return false;
            s->phase=LN_N58_ROOT_REBUILD_VERIFY;
        }else{
            if(!observed(s,io->source->read(io->source->context,s->ce,s->row,w->raw,s->physical_bytes)))return false;
            if(!equal(w->raw,w->encoded,s->physical_bytes))return fail(s,8,false);
            if(s->phase==LN_N58_ROOT_REBUILD_VERIFY)s->phase=LN_N58_ROOT_REBUILD_REVERIFY;
            else{s->row++;s->phase=s->row==s->total_rows?LN_N58_ROOT_REBUILD_IDLE:LN_N58_ROOT_REBUILD_PREPARE;}
        }
        return true;
    }
    if(s->phase==LN_N58_ROOT_REBUILD_IDLE){
        if(!root_current(s)||!prefix_current(s))return fail(s,3,false);
        if(!observed(s,io->idle(io->source->context)))return false;
        s->active=false;s->complete=true;s->phase=LN_N58_ROOT_REBUILD_DONE;
        io->frozen=io->active=io->source->active=false;return true;
    }
    return fail(s,1,true);
}
