#include "recovery_capture.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool identity(const uint8_t *p){unsigned a=0,b=0;for(unsigned n=0;n<32;n++){a|=p[n];b|=p[n]^255u;}return a&&b;}
static bool fail(struct ln_n58_recovery_capture *s,unsigned e){s->error=e;s->active=false;return false;}
static void begin(struct ln_n58_recovery_capture *s,const struct ln_n58_recovery_root *root,
    const uint8_t *nonce,uint32_t epoch,uint32_t mapping_epoch,
    struct ln_n58_recovery_slice *slices,unsigned capacity,bool provisional){
    *s=(struct ln_n58_recovery_capture){.policy={.banks=4,.blocks=root->state.physical_blocks,
            .image_bytes=root->recovery_bytes,.wal_abi=root->wal_abi},.slices=slices,.capacity=capacity,
        .media_first=root->state.media_first_page,.media_pages=root->state.media_pages,
        .epoch=epoch,.mapping_epoch=mapping_epoch,.active=true,.provisional=provisional};
    for(unsigned k=0;k<32;k++){
        s->policy.installation_id[k]=root->state.installation_id[k];s->policy.mount_nonce[k]=nonce[k];
        s->policy.image_sha256[k]=root->recovery_sha256[k];
    }
    ln_sha256_init(&s->hash);
}
bool ln_n58_recovery_capture_begin(struct ln_n58_recovery_capture *s,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_installation *installation,
    const uint8_t *nonce,uint32_t mapping_epoch,struct ln_n58_recovery_slice *slices,unsigned capacity){
    if(!capacity||capacity>1024u||!mapping_epoch||mapping_epoch==UINT32_MAX||
       ((uintptr_t)s&3u)||((uintptr_t)h&7u)||((uintptr_t)installation&3u)||((uintptr_t)slices&3u))return false;
    const void *p[]={s,h,installation,nonce,slices};
    const unsigned n[]={sizeof(*s),sizeof(*h),sizeof(*installation),32,capacity*sizeof(*slices)};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(p[a],n[a],p[b],n[b]))return false;
    if(s->active||!h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       !h->epoch||h->epoch==UINT32_MAX||h->epoch<=s->epoch||
       h->latest_pristine_mask!=7u||h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       h->latest.state.flags||!identity(nonce)||
       !ln_n58_recovery_installation_matches(installation,&h->latest))return false;
    begin(s,&h->latest,nonce,h->epoch,mapping_epoch,slices,capacity,false);return true;
}
bool ln_n58_recovery_capture_proposal_begin(struct ln_n58_recovery_capture *s,
    const struct ln_n58_recovery_root *root,const struct ln_n58_recovery_installation *installation,
    const uint8_t *nonce,uint32_t epoch,uint32_t mapping_epoch,
    struct ln_n58_recovery_slice *slices,unsigned capacity){
    if(!capacity||capacity>1024u||!epoch||epoch==UINT32_MAX||!mapping_epoch||mapping_epoch==UINT32_MAX||
       ((uintptr_t)s&3u)||((uintptr_t)root&7u)||((uintptr_t)installation&3u)||((uintptr_t)slices&3u))return false;
    const void *p[]={s,root,installation,nonce,slices};
    const unsigned n[]={sizeof(*s),sizeof(*root),sizeof(*installation),32,capacity*sizeof(*slices)};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(p[a],n[a],p[b],n[b]))return false;
    if(s->active||epoch<=s->epoch||!identity(nonce)||
       root->state.generation!=1u||root->state.membership_generation!=1u||root->state.flags||
       root->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||root->native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||
       root->map_schema||root->map.bytes||root->map.fragments||!ln_bytes_zero(root->map.sha256,32)||
       !ln_n58_recovery_installation_matches(installation,root))return false;
    begin(s,root,nonce,epoch,mapping_epoch,slices,capacity,true);return true;
}
bool ln_n58_recovery_capture_add(struct ln_n58_recovery_capture *s,uint32_t epoch,uint32_t offset,
    const struct ln_n58_volume_source *source,const uint8_t *data,unsigned count){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return false;
    unsigned allocated=s->capacity*sizeof(*s->slices);
    if(!s->capacity||s->capacity>1024u||s->count>s->capacity||
       !separate(s,sizeof(*s),source,sizeof(*source))||!separate(s,sizeof(*s),data,512)||
       !separate(source,sizeof(*source),data,512)||
       !separate(s->slices,allocated,s,sizeof(*s))||!separate(s->slices,allocated,source,sizeof(*source))||
       !separate(s->slices,allocated,data,512)||((uintptr_t)source&3u))return fail(s,1);
    if(source->epoch!=s->mapping_epoch||offset!=s->copied||s->copied>=s->policy.image_bytes||
       count!=(s->policy.image_bytes-s->copied<512u?s->policy.image_bytes-s->copied:512u)||
       source->bytes!=512u||(source->offset&511u)||source->offset>3584u||source->ce>=4u||
       source->row<128u||source->row>=s->policy.blocks*128u||
       source->lpn<s->media_first||source->lpn-s->media_first>=s->media_pages||
       source->reserved[0]||source->reserved[1]||source->reserved[2])return fail(s,2);
    struct ln_n58_recovery_slice next={.ce=source->ce,.row=source->row,.offset=source->offset,.bytes=(uint16_t)count};
    if(s->count){
        struct ln_n58_recovery_slice *last=s->slices+s->count-1u;
        if(last->ce==next.ce&&last->row==next.row&&last->offset+last->bytes==next.offset){
            last->bytes=(uint16_t)(last->bytes+count);ln_sha256_update(&s->hash,data,count);s->copied+=count;return true;
        }
    }
    if(s->count==s->capacity)return fail(s,3);
    s->slices[s->count++]=next;ln_sha256_update(&s->hash,data,count);s->copied+=count;return true;
}
unsigned ln_n58_recovery_capture_finish(struct ln_n58_recovery_capture *s,uint32_t epoch,uint8_t *table,unsigned bytes){
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||!s->active||s->epoch!=epoch)return 0;
    if(!s->capacity||s->capacity>1024u||!s->count||s->count>s->capacity||
       !separate(s,sizeof(*s),table,bytes)||!separate(s->slices,s->capacity*sizeof(*s->slices),table,bytes)||
       bytes>LN_N58_RECOVERY_MAP_MAX){fail(s,1);return 0;}
    if(s->copied!=s->policy.image_bytes){fail(s,4);return 0;}
    uint8_t digest[32];ln_sha256_finish(&s->hash,digest);
    unsigned length=ln_n58_recovery_map_bytes(s->count);
    if(!ln_bytes_equal(digest,s->policy.image_sha256,32)||bytes<length||
       !ln_n58_recovery_map_encode(&s->policy,s->slices,s->count,table,length)){fail(s,5);return 0;}
    s->active=false;s->complete=true;return length;
}
