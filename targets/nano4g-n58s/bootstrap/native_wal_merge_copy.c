#include "native_wal_merge.h"
#include "media_page.h"
#include "native_wal_media.h"
#include "native_wal_verify.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool erased(const uint8_t *p,unsigned n){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    return ln_n58_wal_media_erased(p,n);
#else
    for(unsigned j=0;j<n;j++)if(p[j]!=255u)return false;return true;
#endif
}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool current(const struct ln_n58_wal_merge_copy *s){
    const struct ln_n58_wal_writer *w=s->writer;
    const struct ln_n58_wal_data *d=s->data;
    return s->started&&!s->unsafe_latched&&w->active&&w->frozen&&!w->unsafe_latched&&
        w->source==d->source&&w->consumed_epoch==s->epoch&&d->epoch==s->epoch&&
        d->complete&&!d->active&&!d->error&&!d->unsafe_latched&&
        w->source->epoch==s->epoch&&w->source->active&&!w->source->unsafe_latched;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static const struct ln_n58_wal_merge_copy *programming_merge;
bool ln_n58_wal_merge_program_order(unsigned ce,uint32_t row,const uint8_t *frame,unsigned bytes,
    uint32_t *epoch,unsigned *page){
    const struct ln_n58_wal_merge_copy *s=programming_merge;
    if(!s||!current(s)||!s->active||s->complete||s->handed_off||s->canceled||s->error||
       s->phase!=LN_N58_MERGE_PROGRAM||s->page>=512u||ce!=(s->page&3u)||
       row!=(uint32_t)s->destination[ce]*128u+s->page/4u||frame!=s->work->encoded||bytes!=s->physical_bytes)return false;
    *epoch=s->epoch;*page=s->page;return true;
}
#endif
static bool fail(struct ln_n58_wal_merge_copy *s,unsigned why,bool uncertain){
    if(!s->error)s->error=why;s->active=s->complete=false;s->phase=LN_N58_MERGE_FAILED;
    struct ln_n58_wal_writer *w=s->writer;
    if(uncertain||!current(s)){
        s->unsafe_latched=w->unsafe_latched=w->source->unsafe_latched=true;
    }else{
        /* Dirty uncommitted destinations cannot be reused from the old view. */
        w->frozen=w->active=w->source->active=false;
    }
    return false;
}
static bool observed(struct ln_n58_wal_merge_copy *s,enum ln_n58_recovery_read_result status){
    if(!current(s))return fail(s,1,true);
    if(status==LN_N58_RECOVERY_READ_IDLE)return true;
    return fail(s,2,status!=LN_N58_RECOVERY_READ_FAILED);
}
static bool detail(struct ln_n58_wal_merge_copy *s,unsigned why,unsigned which){
    s->fault_detail=which;return fail(s,why,false);
}
static bool encode_payload(struct ln_n58_wal_merge_copy *s,const uint8_t *payload){
    uint8_t metadata[10];ln_write_le32(metadata,s->logical*512u+s->page);ln_write_le32(metadata+4,s->sequence);
    metadata[8]=255;metadata[9]=0x41;
    if(!ln_n58_media_page_encode(payload,metadata,s->data->base->wire[80+(s->page&3u)],
        s->work->encoded,s->physical_bytes))return detail(s,4,LN_N58_MERGE_DETAIL_DESTINATION_ENCODE);
    ln_n58_wal_seal(s->work->encoded,s->physical_bytes,s->encoded_sha256);
    s->phase=LN_N58_MERGE_EMPTY;return true;
}
#ifdef LN_N58_WAL_REPLACE_BYTES
static bool replacement_bound(const struct ln_n58_wal_merge_copy *s){
    const __typeof__(s->work->replacement) *r=&s->work->replacement;
    return r->owner==s&&r->input&&r->input==s->replacement_input&&r->epoch==s->epoch&&
        r->logical==s->logical&&r->target==s->target&&r->sequence==s->sequence&&
        equal(r->destination,s->destination,sizeof(s->destination))&&equal(r->proposal,s->proposal_sha256,32)&&
        ln_n58_wal_matches(r,sizeof(*r),s->replacement_binding);
}
bool ln_n58_wal_merge_replacement_verified(const struct ln_n58_wal_merge_copy *s,const uint8_t expected[32]){
    return s&&expected&&s->replacement_input&&s->work&&s->started&&s->complete&&!s->active&&!s->canceled&&
        !s->error&&!s->unsafe_latched&&s->phase==LN_N58_MERGE_READY&&s->page==512u&&replacement_bound(s)&&
        equal(s->work->replacement.expected,expected,32)&&equal(s->work->replacement_sha256,expected,32);
}
#endif
static bool source_payload(struct ln_n58_wal_merge_copy *s){
    const struct ln_n58_wal_data *d=s->data;const struct ln_n58_wal_baseline *v=d->base;
    uint32_t lpn=s->logical*512u+s->page,sequence=0,row=0;
    unsigned ce=0;bool native=false,have;
    struct ln_n58_wal_baseline_source old;
    have=ln_n58_wal_baseline_lookup(v,lpn,&old);
    if(have){sequence=old.sequence;row=old.row;ce=old.ce;}
    for(unsigned n=0;n<d->slots;n++)if(d->entry[n].lpn==lpn&&(!have||d->entry[n].sequence>sequence)){
        const struct ln_n58_wal_data_unit *u=d->unit+n/128u;
        sequence=d->entry[n].sequence;row=(uint32_t)u->block*128u+n%128u;ce=u->ce;have=native=true;
    }
    if(!have){
        /* Missing lookup is not permission to invent bytes from a failed or
         * excluded mapping. Only an explicitly never-observed reservation with
         * no log entry may be provisioned, after its exact raw FF read below. */
        if(ln_read_le16(v->section[3]+6u*s->logical)!=UINT16_MAX||
           ln_read_le32(v->section[3]+6u*s->logical+2u))return fail(s,3,false);
        for(unsigned n=0;n<v->logs;n++){
            const uint8_t *log=v->section[4]+n*3076u;
            if(ln_read_le16(log+2)==s->logical&&ln_read_le16(log+4+2u*s->page)!=UINT16_MAX)
                return fail(s,3,false);
        }
        uint16_t pb;ce=s->page&3u;
        if(!ln_n58_wal_baseline_physical(v,ce,ln_read_le16(v->section[5]+2u*s->logical),&pb))return fail(s,3,false);
        row=(uint32_t)pb*128u+s->page/4u;
    }
    if(!observed(s,d->source->read(d->source->context,ce,row,s->work->raw,s->physical_bytes)))return false;
    if(!have){
        if(!erased(s->work->raw,s->physical_bytes))return fail(s,3,false);
        for(unsigned n=0;n<4096;n++)s->work->payload[n]=0;
    }else{
        if(ln_n58_media_page_decode(s->work->raw,s->physical_bytes,v->wire[80+ce],true,s->work->payload)<0)
            return detail(s,4,LN_N58_MERGE_DETAIL_SOURCE_DECODE);
        const uint8_t *raw=s->work->raw;uint32_t actual=ln_read_le32(raw+4);
        bool sequence_ok=actual==sequence||(!native&&old.closed&&old.page<511u&&actual<sequence&&v->sequence-actual<0x80000000u);
        if(ln_read_le32(raw)!=lpn||!sequence_ok||raw[8]!=255u||
           (native?raw[9]!=LN_N58_WAL_DATA_TYPE:(raw[9]!=0x40u&&raw[9]!=0x41u)))
            return detail(s,4,LN_N58_MERGE_DETAIL_SOURCE_METADATA);
    }
    return encode_payload(s,s->work->payload);
}
static bool copy_begin(struct ln_n58_wal_merge_copy *s,const struct ln_n58_wal_data *d,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *writer,
    struct ln_n58_wal_merge_copy_work *w,uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout,bool retain,
    const uint8_t *payload,const uint8_t *expected){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||s->started||!span(d,sizeof(*d))||
       !span(writer,sizeof(*writer))||(((uintptr_t)d|(uintptr_t)writer)&3u)||
       writer->source!=d->source||!writer->program||!writer->idle||
       writer->active||writer->unsafe_latched||!writer->frozen||writer->consumed_epoch>=d->epoch||
       !timeout||timeout>0x7fffffffu||((uintptr_t)w&31u)||
       !separate(s,sizeof(*s),w,sizeof(*w))||!separate(s,sizeof(*s),proposal,capacity)||
       !separate(writer,sizeof(*writer),s,sizeof(*s))||!separate(writer,sizeof(*writer),w,sizeof(*w))||
       !separate(writer,sizeof(*writer),proposal,capacity)||!separate(w,sizeof(*w),proposal,capacity))return false;
    if(!span(d->base,sizeof(*d->base))||!span(d->work,sizeof(*d->work))||!span(d->pins,sizeof(*d->pins))||
       !span(d->source,sizeof(*d->source))||!d->slots||d->slots>LN_N58_WAL_DATA_SLOTS)return false;
    const void *input[]={d,d->base,d->base->wire,d->base->policy,d->base->work,d->work,d->pins,d->init,
        d->overlay.wire,d->entry,d->source};
    const unsigned bytes[]={sizeof(*d),sizeof(*d->base),d->base->bytes,sizeof(*d->base->policy),
        sizeof(*d->base->work),sizeof(*d->work),sizeof(*d->pins),4096,d->overlay.bytes,
        d->slots*sizeof(*d->entry),sizeof(*d->source)};
    for(unsigned n=0;n<11;n++)if(!separate(s,sizeof(*s),input[n],bytes[n])||
        !separate(w,sizeof(*w),input[n],bytes[n])||!separate(writer,sizeof(*writer),input[n],bytes[n]))return false;
#ifdef LN_N58_WAL_REPLACE_BYTES
    if(payload){
        const void *mut[]={s,writer,w,proposal};const unsigned sizes[]={sizeof(*s),sizeof(*writer),sizeof(*w),capacity};
        if(!separate(payload,LN_N58_WAL_REPLACE_BYTES,expected,32))return false;
        for(unsigned n=0;n<4;n++)if(!separate(payload,LN_N58_WAL_REPLACE_BYTES,mut[n],sizes[n])||
            !separate(expected,32,mut[n],sizes[n]))return false;
        for(unsigned n=0;n<11;n++)if(!separate(payload,LN_N58_WAL_REPLACE_BYTES,input[n],bytes[n])||
            !separate(expected,32,input[n],bytes[n]))return false;
        unsigned selected;bool keep;
        if(!ln_n58_wal_merge_replace_target(d,logical,&selected,&keep)||selected!=target||keep!=retain)return false;
        uint8_t sha[32];digest(payload,LN_N58_WAL_REPLACE_BYTES,sha);if(!equal(sha,expected,32))return false;
    }
#else
    (void)payload;(void)expected;
#endif
    unsigned length=retain?ln_n58_wal_merge_preserving_pins_propose(d,logical,target,&w->proposal,proposal,capacity):
        ln_n58_wal_merge_propose(d,logical,target,&w->proposal,proposal,capacity);
    if(!length)return false;
    uint16_t destination[4];
    for(unsigned ce=0;ce<4;ce++)if(!ln_n58_wal_baseline_physical(d->base,ce,target,destination+ce))return false;
    *s=(struct ln_n58_wal_merge_copy){.data=d,.writer=writer,.work=w,.proposal=proposal,.epoch=d->epoch,
        .logical=logical,.target=target,.sequence=ln_read_le32(proposal+60),.bytes=length,
        .physical_bytes=ln_read_le32(d->base->wire+28),.deadline=now+timeout,.phase=LN_N58_MERGE_READ,
        .started=true,.active=true,.preserves_recovery_pins=retain};
    for(unsigned ce=0;ce<4;ce++)s->destination[ce]=destination[ce];
    for(unsigned n=0;n<32;n++){s->base_sha256[n]=d->base_sha256[n];s->overlay_sha256[n]=d->overlay_sha256[n];}
    digest(proposal,length,s->proposal_sha256);
#ifdef LN_N58_WAL_REPLACE_BYTES
    w->replacement.owner=0;
    if(payload){
        s->replacement_input=payload;
        w->replacement=(__typeof__(w->replacement)){.owner=s,.input=payload,.epoch=s->epoch,
            .logical=logical,.target=target,.sequence=s->sequence};
        __builtin_memcpy(w->replacement.destination,destination,sizeof(destination));
        __builtin_memcpy(w->replacement.expected,expected,32);__builtin_memcpy(w->replacement.proposal,s->proposal_sha256,32);
        ln_n58_wal_seal(&w->replacement,sizeof(w->replacement),s->replacement_binding);
        ln_sha256_init(&w->replacement_readback);
    }
#endif
    writer->consumed_epoch=d->epoch;
    writer->active=writer->source->active=true;return true;
}
bool ln_n58_wal_merge_copy_begin(struct ln_n58_wal_merge_copy *s,const struct ln_n58_wal_data *d,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *writer,
    struct ln_n58_wal_merge_copy_work *w,uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout){
    return copy_begin(s,d,logical,target,writer,w,proposal,capacity,now,timeout,false,0,0);
}
bool ln_n58_wal_merge_copy_preserving_pins_begin(struct ln_n58_wal_merge_copy *s,const struct ln_n58_wal_data *d,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *writer,
    struct ln_n58_wal_merge_copy_work *w,uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout){
    return copy_begin(s,d,logical,target,writer,w,proposal,capacity,now,timeout,true,0,0);
}
#ifdef LN_N58_WAL_REPLACE_BYTES
bool ln_n58_wal_merge_copy_replace_begin(struct ln_n58_wal_merge_copy *s,const struct ln_n58_wal_data *d,
    unsigned logical,unsigned target,struct ln_n58_wal_writer *writer,struct ln_n58_wal_merge_copy_work *w,
    uint8_t *proposal,unsigned capacity,uint32_t now,uint32_t timeout,const uint8_t *payload,
    unsigned bytes,const uint8_t expected[32],bool retain){
    return payload&&bytes==LN_N58_WAL_REPLACE_BYTES&&
        copy_begin(s,d,logical,target,writer,w,proposal,capacity,now,timeout,retain,payload,expected);
}
#endif
void ln_n58_wal_merge_copy_cancel(struct ln_n58_wal_merge_copy *s){
    if(s&&s->started&&!s->handed_off&&(s->active||s->complete)){s->canceled=true;s->active=true;s->complete=false;}
}
bool ln_n58_wal_merge_copy_prepared(const struct ln_n58_wal_merge_copy *s){
    if(!s||s->active||!s->complete||s->handed_off||s->canceled||s->error||s->phase!=LN_N58_MERGE_READY||
       s->page!=512u||!current(s))return false;
#ifdef LN_N58_WAL_REPLACE_BYTES
    if((s->replacement_input||s->work->replacement.owner)&&
       !ln_n58_wal_merge_replacement_verified(s,s->work->replacement.expected))return false;
#endif
    uint8_t sha[32];digest(s->proposal,s->bytes,sha);if(!equal(sha,s->proposal_sha256,32))return false;
    digest(s->data->base->wire,s->data->base->bytes,sha);if(!equal(sha,s->base_sha256,32))return false;
    digest(s->data->overlay.wire,s->data->overlay.bytes,sha);return equal(sha,s->overlay_sha256,32);
}
bool ln_n58_wal_merge_copy_poll(struct ln_n58_wal_merge_copy *s,uint32_t now){
    if(!s||!s->started||s->handed_off||s->phase==LN_N58_MERGE_FAILED)return false;
    if(!current(s))return fail(s,1,true);
    if(s->canceled||(int32_t)(now-s->deadline)>=0)return fail(s,s->canceled?5u:6u,false);
    if(s->complete)return ln_n58_wal_merge_copy_prepared(s);
    if(!s->active||s->page>512u)return fail(s,1,true);
#ifdef LN_N58_WAL_REPLACE_BYTES
    if(s->replacement_input||s->work->replacement.owner){
        if(!replacement_bound(s))return fail(s,9,false);
        if(s->phase==LN_N58_MERGE_READ){
            if(s->page>=512u)return fail(s,9,false);
            return encode_payload(s,s->replacement_input+4096u*s->page);
        }
    }
#endif
    if(s->phase==LN_N58_MERGE_READ)return source_payload(s);
    struct ln_n58_wal_writer *io=s->writer;
    if(s->phase==LN_N58_MERGE_IDLE){
        if(!observed(s,io->idle(io->source->context)))return false;
#ifdef LN_N58_WAL_REPLACE_BYTES
        if(s->replacement_input){
            if(!replacement_bound(s)||s->work->replacement_readback.bytes!=LN_N58_WAL_REPLACE_BYTES||
               !ln_n58_wal_matches(s->replacement_input,LN_N58_WAL_REPLACE_BYTES,s->work->replacement.expected))
                return fail(s,9,false);
            ln_sha256_finish(&s->work->replacement_readback,s->work->replacement_sha256);
            if(!equal(s->work->replacement_sha256,s->work->replacement.expected,32))return fail(s,9,false);
        }
#endif
        s->active=false;s->complete=true;s->phase=LN_N58_MERGE_READY;
        return ln_n58_wal_merge_copy_prepared(s);
    }
    if(s->page>=512u)return fail(s,1,false);
    unsigned ce=s->page&3u;uint32_t row=(uint32_t)s->destination[ce]*128u+s->page/4u;
    if(s->phase==LN_N58_MERGE_EMPTY){
        if(!observed(s,io->source->read(io->source->context,ce,row,s->work->raw,s->physical_bytes)))return false;
        if(!erased(s->work->raw,s->physical_bytes))return fail(s,7,false);
        s->phase=LN_N58_MERGE_PROGRAM;return true;
    }
    if(s->phase==LN_N58_MERGE_PROGRAM){
        if(!ln_n58_wal_matches(s->work->encoded,s->physical_bytes,s->encoded_sha256))
            return detail(s,4,LN_N58_MERGE_DETAIL_ENCODED_DIGEST);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(programming_merge)return fail(s,1,true);
        programming_merge=s;
#endif
        enum ln_n58_recovery_read_result result=io->program(io->source->context,ce,row,s->work->encoded,s->physical_bytes);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        programming_merge=0;
#endif
        if(!observed(s,result))return false;
        s->phase=LN_N58_MERGE_VERIFY;return true;
    }
    if(s->phase==LN_N58_MERGE_VERIFY||s->phase==LN_N58_MERGE_REVERIFY){
        if(!ln_n58_wal_matches(s->work->encoded,s->physical_bytes,s->encoded_sha256))
            return detail(s,4,LN_N58_MERGE_DETAIL_ENCODED_DIGEST);
        if(!observed(s,io->source->read(io->source->context,ce,row,s->work->raw,s->physical_bytes)))return false;
        if(ln_n58_wal_media_data_readback(s->work->raw,s->work->encoded,
            s->physical_bytes,s->data->base->wire[80+ce])<0)return fail(s,8,false);
        if(s->phase==LN_N58_MERGE_VERIFY)s->phase=LN_N58_MERGE_REVERIFY;
        else{
#ifdef LN_N58_WAL_REPLACE_BYTES
            if(s->replacement_input){
                unsigned parity=s->data->base->wire[80+ce];
                if(!replacement_bound(s)||s->work->replacement_readback.bytes!=4096u*s->page||
                   ln_read_le32(s->work->raw)!=s->logical*512u+s->page||ln_read_le32(s->work->raw+4)!=s->sequence||
                   s->work->raw[8]!=255u||s->work->raw[9]!=0x41u)return fail(s,9,false);
                for(unsigned i=0;i<8u;i++)
                    ln_sha256_update(&s->work->replacement_readback,s->work->raw+10u+parity+i*(512u+parity),512);
            }
#endif
            s->page++;s->phase=s->page==512u?LN_N58_MERGE_IDLE:LN_N58_MERGE_READ;
        }
        return true;
    }
    return fail(s,1,true);
}
