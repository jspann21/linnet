#include "recovery_pool.h"
#include "initial_quarantine.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool identity(const uint8_t *p){unsigned a=0,b=0;for(unsigned n=0;n<32;n++){a|=p[n];b|=p[n]^255u;}return a&&b;}
static bool ff(const uint8_t *p,unsigned bytes){for(unsigned n=0;n<bytes;n++)if(p[n]!=255u)return false;return true;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool evidence_valid(const uint8_t *e,const struct ln_n58_recovery_root *r,unsigned epoch,bool fresh){
    const uint8_t magic[]={'L','N','N','4','A','D','M','1'};
    if(!equal(e,magic,8)||ln_read_le32(e+8)!=1u||ln_read_le32(e+12)!=1024u||
       ln_read_le32(e+16)!=epoch||!ln_read_le32(e+20)||ln_read_le32(e+20)==UINT32_MAX||
       ln_read_le32(e+24)!=4u||ln_read_le32(e+28)!=r->state.physical_blocks||
       ln_read_le32(e+32)!=r->state.physical_bytes||ln_read_le32(e+36)!=r->state.usable||
       ln_read_le32(e+40)!=512u||ln_read_le32(e+44)!=(r->state.usable-23u)*512u||
       ln_read_le32(e+52)>=r->state.usable*512u||ln_read_le32(e+60)<8u||ln_read_le32(e+60)>20u||
       !ff(e+70,2)||!ff(e+76,4)||!identity(e+112)||!identity(e+144)||
       !equal(e+304,r->state.factory_sha256,128)||ln_read_le32(e+1020)!=ln_crc32(e,1020))return false;
    if(!fresh||r->native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED){
        if(ln_read_le32(e+48)!=r->state.control_usn||ln_read_le32(e+56)!=r->state.data_sequence||
           !equal(e+80,r->state.context_sha256,32)||!equal(e+176,r->state.vfl_sha256,128))return false;
        for(unsigned n=0;n<3;n++)if(ln_read_le16(e+64+2u*n)!=r->state.controls[n])return false;
    }
    for(unsigned ce=0;ce<4;ce++){
        unsigned vr=ln_read_le32(e+432+4u*ce),fr=ln_read_le32(e+448+4u*ce);
        if(e[72+ce]!=r->state.parity[ce]||vr<128u||vr>=r->state.physical_blocks*128u||(vr&7u)||
           fr<128u||fr>=r->state.physical_blocks*128u)return false;
    }
    unsigned count=ln_read_le32(e+60);
    for(unsigned n=0;n<count;n++){
        const uint8_t *u=e+464+12u*n;unsigned vb=ln_read_le16(u);
        if(!vb||vb>=r->state.usable||u[2]||u[3]||
           (n&&ln_read_le16(u-12)>=vb))return false;
        for(unsigned c=0;c<3;c++)if(vb==ln_read_le16(e+64+2u*c))return false;
        for(unsigned ce=0;ce<4;ce++){
            unsigned pb=ln_read_le16(u+4+2u*ce);
            if(!pb||pb>=r->state.physical_blocks)return false;
            for(unsigned before=0;before<n;before++)if(ln_read_le16(e+468+12u*before+2u*ce)==pb)return false;
        }
    }
    return ff(e+464+12u*count,1020u-464u-12u*count);
}
static bool prepare_pool(const struct ln_n58_recovery_root_scan *h,
    const struct ln_n58_recovery_capture *c,const struct ln_n58_recovery_reference *r,
    const uint8_t *table,unsigned bytes,const struct ln_n58_recovery_pins *pins,
    const uint8_t *e,unsigned tears,struct ln_n58_recovery_pool_work *w,uint8_t *out,bool fresh){
    if(!bytes||bytes>LN_N58_RECOVERY_MAP_MAX||((uintptr_t)h&7u)||
       (((uintptr_t)c|(uintptr_t)r|(uintptr_t)pins|(uintptr_t)w)&3u))return false;
    const void *p[]={h,c,r,table,pins,e,w,out};
    const unsigned sizes[]={sizeof(*h),sizeof(*c),sizeof(*r),bytes,sizeof(*pins),1024,sizeof(*w),4096};
    for(unsigned a=0;a<8;a++)for(unsigned b=0;b<a;b++)if(!separate(p[a],sizes[a],p[b],sizes[b]))return false;
    if(!c->capacity||c->capacity>1024u||!c->count||c->count>c->capacity||
       ((uintptr_t)c->slices&3u))return false;
    for(unsigned n=0;n<8;n++)if(!separate(p[n],sizes[n],c->slices,c->capacity*sizeof(*c->slices)))return false;
    if(!h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||
       !h->epoch||h->epoch==UINT32_MAX||h->latest_mask!=7u||h->latest_pristine_mask!=7u||
       h->latest.state.flags||h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       !h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       c->active||!c->complete||c->provisional||c->error||c->epoch!=h->epoch||!c->mapping_epoch||c->mapping_epoch==UINT32_MAX||
       c->copied!=h->latest.recovery_bytes||c->media_first!=h->latest.state.media_first_page||
       c->media_pages!=h->latest.state.media_pages||c->policy.banks!=4u||
       c->policy.blocks!=h->latest.state.physical_blocks||c->policy.image_bytes!=h->latest.recovery_bytes||
       c->policy.wal_abi!=h->latest.wal_abi||!equal(c->policy.installation_id,h->latest.state.installation_id,32)||
       !equal(c->policy.image_sha256,h->latest.recovery_sha256,32)||
       !ln_n58_recovery_reference_valid(r)||r->bytes!=bytes||bytes!=ln_n58_recovery_map_bytes(c->count)||
       !ln_n58_recovery_map_validate(&c->policy,table,bytes,r->sha256)||
       !pins->complete||pins->banks!=4u||pins->physical_blocks!=h->latest.state.physical_blocks||
       !equal(pins->installation_id,c->policy.installation_id,32)||!equal(pins->mount_nonce,c->policy.mount_nonce,32)||
       !equal(pins->map_sha256,r->sha256,32)||!equal(pins->recovery_sha256,c->policy.image_sha256,32)||
       !ln_n58_context_capacity(h->capacity,tears,r->fragments)||
       !ln_n58_recovery_root_encode(&h->latest,w->canonical,w->projection))return false;
    uint8_t hash[32];digest(w->canonical,4096,hash);
    if(!equal(hash,h->latest_digest,32)||h->capacity!=128u-(h->latest.state.apple_bytes+1535u)/1536u||
       !evidence_valid(e,&h->latest,c->mapping_epoch,fresh))return false;
#ifdef LINNET_N58_DEVICE_VFL
    if(!ln_n58_volume_vfl_pins(c->mapping_epoch,pins))return false;
#endif
    for(unsigned n=0;n<3;n++)if(h->high_water[n]>h->capacity||h->free_pages[n]!=h->capacity-h->high_water[n]||
        !h->latest_page[n]||h->latest_page[n]>h->high_water[n])return false;
    for(unsigned n=0;n<c->count;n++){
        struct ln_n58_recovery_slice slice;
        if(!ln_n58_recovery_map_slice(table,bytes,n,&slice)||!equal(&slice,c->slices+n,sizeof(slice))||
           !ln_n58_recovery_pins_protected(pins,slice.ce,slice.row))return false;
    }
    struct ln_n58_context_plan plan={.kind=LN_N58_CONTEXT_INIT,.control_usn=ln_read_le32(e+48),
        .data_sequence=ln_read_le32(e+56),.unit=w->units,.admission_record=e};
    struct ln_n58_initial_quarantine_target target;
    int enrollment=ln_n58_initial_quarantine_candidate(&h->latest,&target);
    if(enrollment<0)return false;
    if(enrollment){
        if(!fresh||h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED)return false;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
        if(!ln_n58_volume_initial_quarantine_remap(c->mapping_epoch,&target,pins))return false;
#else
        if(!ln_n58_volume_initial_quarantine_control(c->mapping_epoch,&target,pins))return false;
        unsigned matches=0;
        for(unsigned i=0;i<3;i++)if(ln_read_le16(e+64+2u*i)==target.virtual_block)matches++;
        if(matches!=1u)return false;
#endif
        for(unsigned i=0;i<c->count;i++)if(c->slices[i].ce==target.ce&&
            c->slices[i].row/128u==target.physical_block)return false;
    }
    unsigned selected=0;
    for(unsigned n=0;n<ln_read_le32(e+60);n++){
        const uint8_t *entry=e+464+12u*n;unsigned vb=ln_read_le16(entry);bool excluded=false;
        for(unsigned ce=0;ce<4;ce++){
            unsigned pb=ln_read_le16(entry+4+2u*ce);
            if(ln_n58_recovery_pins_protected(pins,ce,pb*128u))excluded=true;
            /* Independently subtract every R block even if a caller damaged
             * the deny-set bitmap after it was constructed. */
            for(unsigned k=0;k<c->count;k++)if(c->slices[k].ce==ce&&c->slices[k].row/128u==pb)excluded=true;
        }
        if(enrollment&&((LN_N58_INITIAL_QUARANTINE_REQUIRED==LN_N58_INITIAL_QUARANTINE_CONTROL&&vb==target.virtual_block)||
           ln_read_le16(entry+4+2u*target.ce)==target.physical_block))return false;
        if(excluded)continue;
        for(unsigned ce=0;ce<4;ce++)w->units[plan.units++]=(struct ln_n58_context_unit){
            .block=ln_read_le16(entry+4+2u*ce),.virtual_block=(uint16_t)vb,.ce=(uint8_t)ce,
            .role=selected<7u?LN_N58_CONTEXT_METADATA:LN_N58_CONTEXT_DATA};
        selected++;
    }
    if(selected<8u)return false;
    /* Canonical physical order is independent of VFL replacement ordering. */
    for(unsigned n=1;n<plan.units;n++){
        struct ln_n58_context_unit value=w->units[n];unsigned k=n;
        while(k&&(w->units[k-1].ce>value.ce||(w->units[k-1].ce==value.ce&&w->units[k-1].block>value.block))){
            w->units[k]=w->units[k-1];k--;
        }
        w->units[k]=value;
    }
    for(unsigned n=0;n<3;n++)plan.controls[n]=ln_read_le16(e+64+2u*n);
    for(unsigned n=0;n<32;n++)plan.legacy_sha256[n]=e[80+n];
    for(unsigned n=0;n<128;n++){
        ((uint8_t *)plan.vfl_sha256)[n]=e[176+n];
        ((uint8_t *)plan.factory_sha256)[n]=e[304+n];
    }
    digest(e,1024,plan.admission_sha256);
    struct ln_n58_context_policy policy={.recovery=c->policy,.usable=h->latest.state.usable,
        .media_first_page=c->media_first,.media_pages=c->media_pages};
    return ln_n58_context_encode(&policy,&plan,out);
}
bool ln_n58_recovery_pool_prepare(const struct ln_n58_recovery_root_scan *h,
    const struct ln_n58_recovery_capture *c,const struct ln_n58_recovery_reference *r,
    const uint8_t *table,unsigned bytes,const struct ln_n58_recovery_pins *pins,
    const uint8_t *e,unsigned tears,struct ln_n58_recovery_pool_work *w,uint8_t *out){
    return prepare_pool(h,c,r,table,bytes,pins,e,tears,w,out,false);
}
bool ln_n58_recovery_pool_from_volume(const struct ln_n58_recovery_root_scan *h,
    const struct ln_n58_recovery_capture *c,const struct ln_n58_recovery_reference *r,
    const uint8_t *table,unsigned bytes,const struct ln_n58_recovery_pins *pins,
    unsigned tears,struct ln_n58_recovery_pool_work *w,uint8_t *out){
    if(!span(c,sizeof(*c))||((uintptr_t)c&3u))return false;
    uint8_t evidence[1024];
    if(!ln_n58_volume_evidence(c->mapping_epoch,evidence))return false;
    /* Apple and Rockbox own the legacy checkpoint while Root is CLOSED. */
    return prepare_pool(h,c,r,table,bytes,pins,evidence,tears,w,out,true);
}
