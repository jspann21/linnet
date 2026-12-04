#include "recovery_load.h"
#include "media_page.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool fail(struct ln_n58_recovery_source *s,struct ln_n58_recovery_load_result *r,unsigned e){
    s->active=false;r->error=e;return false;
}
bool ln_n58_recovery_load(const struct ln_n58_recovery_installation *installation,
    const struct ln_n58_recovery_root_scan *head,const uint8_t *table,unsigned bytes,
    struct ln_n58_recovery_source *source,uint8_t *staging,unsigned staging_bytes,
    struct ln_n58_recovery_load_work *work,struct ln_n58_recovery_load_result *result){
    const void *p[]={installation,head,table,source,staging,work,result};
    const unsigned n[]={sizeof(*installation),sizeof(*head),bytes,sizeof(*source),staging_bytes,sizeof(*work),sizeof(*result)};
    if(((uintptr_t)installation&3u)||((uintptr_t)head&7u)||((uintptr_t)source&3u)||
       ((uintptr_t)work&31u)||((uintptr_t)result&3u)||
       staging!=(uint8_t *)(uintptr_t)0x08800000u||staging_bytes>0x00400000u||
       !staging_bytes||bytes>LN_N58_RECOVERY_MAP_MAX)return false;
    for(unsigned a=0;a<7;a++){
        if(!span(p[a],n[a]))return false;
        for(unsigned b=0;b<a;b++)if(!separate(p[a],n[a],p[b],n[b]))return false;
    }
    if(!source->read||source->active||source->unsafe_latched||
       !ln_n58_recovery_installation_matches(installation,&head->latest)||
       staging_bytes<installation->recovery_bytes)return false;
    struct ln_n58_recovery_policy policy;struct ln_n58_recovery_reference reference;
    if(!ln_n58_recovery_root_scan_map(head,source->epoch,&policy,&reference)||bytes!=reference.bytes||
       !ln_n58_recovery_map_validate(&policy,table,bytes,reference.sha256))return false;
    source->active=true;*result=(struct ln_n58_recovery_load_result){0};
    unsigned entries=(bytes-132u)/12u;
    for(unsigned index=0;index<entries;index++){
        struct ln_n58_recovery_slice slice;
        if(!ln_n58_recovery_map_slice(table,bytes,index,&slice)||
           result->copied_bytes>policy.image_bytes||slice.bytes>policy.image_bytes-result->copied_bytes)
            return fail(source,result,1);
        enum ln_n58_recovery_read_result read=source->read(source->context,slice.ce,slice.row,
            work->raw,head->latest.state.physical_bytes);
        if(read!=LN_N58_RECOVERY_READ_IDLE){
            if(read!=LN_N58_RECOVERY_READ_FAILED)source->unsafe_latched=true;
            return fail(source,result,read==LN_N58_RECOVERY_READ_FAILED?2u:3u);
        }
        int corrected=ln_n58_media_page_decode(work->raw,head->latest.state.physical_bytes,
            head->latest.state.parity[slice.ce],true,work->data);
        if(corrected<0)return fail(source,result,4);
        result->corrected_bits+=(unsigned)corrected;
        for(unsigned k=0;k<slice.bytes;k++)staging[result->copied_bytes+k]=work->data[slice.offset+k];
        result->copied_bytes+=slice.bytes;result->completed_slices++;
    }
    if(result->copied_bytes!=policy.image_bytes||
       !ln_n58_recovery_installation_image(installation,staging,result->copied_bytes,&result->image))
        return fail(source,result,5);
    source->active=false;result->complete=true;return true;
}
