#include "initial_quarantine.h"
#include "native_wal_baseline.h"
#include "boot/include/linnet_bytes.h"

__attribute__((weak,aligned(4))) const uint8_t ln_n58_initial_quarantine_policy[512]={0};
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
/* Image-bound LNN4IQM1, version 1, verified-remap-only. Volatile loads keep
 * the marker and its validation in the linked native admission path. */
static const volatile uint32_t remap_mode[6]={0x344e4e4cu,0x314d5149u,1u,1u,0x344e4e4cu,0x444e454du};
#endif

static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
static bool filled(const uint8_t *p,unsigned bytes,uint8_t value){
    for(unsigned i=0;i<bytes;i++)if(p[i]!=value)return false;
    return true;
}
static bool identity(const uint8_t *p,unsigned bytes){
    return !filled(p,bytes,0)&&!filled(p,bytes,255);
}
int ln_n58_initial_quarantine_candidate(const struct ln_n58_recovery_root *root,
    struct ln_n58_initial_quarantine_target *target){
    const uint8_t *p=ln_n58_initial_quarantine_policy;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
    if(remap_mode[0]!=0x344e4e4cu||remap_mode[1]!=0x314d5149u||remap_mode[2]!=1u||remap_mode[3]!=1u||
       remap_mode[4]!=0x344e4e4cu||remap_mode[5]!=0x444e454du)
        return LN_N58_INITIAL_QUARANTINE_REJECTED;
#endif
    if(filled(p,512,0))return LN_N58_INITIAL_QUARANTINE_REQUIRED==LN_N58_INITIAL_QUARANTINE_REMAPPED?
        LN_N58_INITIAL_QUARANTINE_REJECTED:LN_N58_INITIAL_QUARANTINE_ABSENT;
    const uint8_t magic[8]={'L','N','N','4','I','Q','R','1'};
    if(!separate(root,sizeof(*root),target,sizeof(*target))||
       !separate(p,512,target,sizeof(*target))||((uintptr_t)root&7u)||((uintptr_t)target&3u)||
       !ln_bytes_equal(p,magic,8)||ln_read_le32(p+8)!=1u||ln_read_le32(p+12)!=512u||
       ln_read_le32(p+16)!=1u||!filled(p+256,252,0)||
       ln_read_le32(p+508)!=ln_crc32(p,508)||!identity(p+224,32))return -1;
    struct ln_n58_initial_quarantine_target t={
        .ce=ln_read_le32(p+20),.virtual_block=ln_read_le32(p+24),
        .physical_block=ln_read_le32(p+28),.row=ln_read_le32(p+32)};
    uint32_t blocks=ln_read_le32(p+36),bytes=ln_read_le32(p+44);
    if(blocks<128u||blocks>8192u||ln_read_le32(p+40)!=128u||
       (bytes!=4224u&&bytes!=4314u)||t.ce>=4u||!t.virtual_block||t.virtual_block>=blocks||
       !t.physical_block||t.physical_block>=blocks||t.row/128u!=t.physical_block||
       root->state.physical_blocks<128u||root->state.physical_blocks>8192u||
       root->state.usable<=23u||root->state.usable>root->state.physical_blocks||
       (root->state.physical_bytes!=4224u&&root->state.physical_bytes!=4314u))return -1;
    bool applies=blocks==root->state.physical_blocks&&bytes==root->state.physical_bytes;
    for(unsigned ce=0;ce<4;ce++){
        const uint8_t *chip=p+48+12u*ce,*factory=p+96+32u*ce;
        /* Validate every die before deciding whether the rule applies. */
        if(!identity(chip,12)||!identity(factory,32)||
           !identity(root->state.chip_id[ce],12)||!identity(root->state.factory_sha256[ce],32)||
           (ce&&!ln_bytes_equal(root->state.chip_id[0],root->state.chip_id[ce],12)))return -1;
        if(!ln_bytes_equal(chip,root->state.chip_id[ce],12)||
           !ln_bytes_equal(factory,root->state.factory_sha256[ce],32))applies=false;
    }
    /* A matching identity selects the exclusion for native verification. */
    if(!applies)return LN_N58_INITIAL_QUARANTINE_ABSENT;
    if(t.virtual_block>=root->state.usable)return LN_N58_INITIAL_QUARANTINE_REJECTED;
    *target=t;return LN_N58_INITIAL_QUARANTINE_CANDIDATE;
}
unsigned ln_n58_initial_quarantine_alternate(const uint16_t controls[3],unsigned suspect,
    uint32_t commit_page,const uint32_t references[LN_N58_INITIAL_QUARANTINE_REFERENCES]){
    unsigned chosen=0;
    for(unsigned i=0;i<3;i++){
        unsigned block=controls[i];
        if(!block||block==suspect||block==commit_page/512u||(chosen&&chosen<=block))continue;
        unsigned n=0;
        while(n<LN_N58_INITIAL_QUARANTINE_REFERENCES&&references[n]/512u!=block)n++;
        if(n==LN_N58_INITIAL_QUARANTINE_REFERENCES)chosen=block;
    }
    return chosen;
}
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
unsigned ln_n58_initial_quarantine_replacement(const struct ln_n58_initial_quarantine_target *t,
    const uint8_t *vfl,const struct ln_n58_factory_bbt *factory,unsigned usable){
    if(!t||!vfl||!factory||t->ce>=4u||!t->virtual_block||t->virtual_block!=t->physical_block||
       t->virtual_block>=usable||t->row/128u!=t->physical_block||
       ln_read_le16(vfl+0x696)!=usable||ln_read_le32(vfl+0x6da)!=0x10001u)return 0;
    unsigned pool=ln_read_le16(vfl+0x698),blocks=factory->blocks,cursor=ln_read_le16(vfl+0x16);
    if(usable>pool||pool>=blocks||blocks>8192u||blocks-pool>820u||!cursor||cursor>blocks-pool||
       ln_n58_factory_bbt_excluded(factory,t->physical_block))return 0;
    for(unsigned off=0x18;off<0x26;off+=2)if(ln_read_le16(vfl+off))return 0;
    uint8_t sources[1024]={0};
    unsigned replacement=0;
    for(unsigned i=0;i<blocks-pool;i++){
        unsigned vb=ln_read_le16(vfl+0x26+2u*i);
        if(vb==0xffffu)continue;
        if(vb==0xfff0u){if(i<cursor)return 0;continue;}
        if(i>=cursor||vb>=blocks||(sources[vb/8u]&(1u<<(vb%8u))))return 0;
        sources[vb/8u]|=(uint8_t)(1u<<(vb%8u));
        if(vb==t->virtual_block)replacement=pool+i;
    }
    if(!replacement||ln_n58_factory_bbt_excluded(factory,replacement))return 0;
    for(unsigned i=0;i<cursor;i++){
        unsigned pb=pool+i;
        if(ln_read_le16(vfl+0x26+2u*i)!=0xffffu&&(sources[pb/8u]&(1u<<(pb%8u))))return 0;
    }
    for(unsigned i=0;i<4;i++){
        unsigned ring=ln_read_le16(vfl+0x68eu+2u*i);
        /* Ring locations are direct physical addresses. Their same-numbered
         * virtual endpoints can legitimately have their own spare mappings. */
        if(!ring||ring>=usable||ring==t->physical_block||ln_n58_factory_bbt_excluded(factory,ring))return 0;
        for(unsigned j=0;j<i;j++)if(ln_read_le16(vfl+0x68eu+2u*j)==ring)return 0;
    }
    /* The only ordinary destination below pool is the direct VB. Its unique
     * consumed slot redirects it above pool. No other virtual endpoint,
     * including every BASE/log/free/control owner, can reach the old PB. */
    return replacement;
}
#endif
int ln_n58_initial_quarantine_control(const struct ln_n58_recovery_root *root,
    const uint8_t init[4096],const struct ln_n58_recovery_pins *pins,
    const struct ln_n58_wal_baseline *base,unsigned *virtual_block){
    struct ln_n58_initial_quarantine_target t;
    int enrolled=ln_n58_initial_quarantine_candidate(root,&t);
    if(enrolled!=LN_N58_INITIAL_QUARANTINE_CANDIDATE)return enrolled;
    struct ln_n58_context_policy context;
    if(!separate(virtual_block,sizeof(*virtual_block),init,4096)||
       !separate(virtual_block,sizeof(*virtual_block),pins,sizeof(*pins))||
       !separate(virtual_block,sizeof(*virtual_block),root,sizeof(*root))||
       !separate(virtual_block,sizeof(*virtual_block),base,sizeof(*base))||
       (((uintptr_t)virtual_block|(uintptr_t)pins|(uintptr_t)base)&3u)||
       (root->native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL&&root->native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE)||
       !ln_n58_context_policy_from_root(root,&context)||
       !ln_n58_context_original_admission(&context,init,root->state.context_sha256)||
       !pins->complete||pins->banks!=4u||pins->physical_blocks!=root->state.physical_blocks||
       !ln_bytes_equal(pins->installation_id,root->state.installation_id,32)||
       !ln_bytes_equal(pins->mount_nonce,root->state.mount_nonce,32)||
       !ln_bytes_equal(pins->map_sha256,root->map.sha256,32)||
       !ln_bytes_equal(pins->recovery_sha256,root->recovery_sha256,32)||
       !ln_bytes_equal(init+336,(const uint8_t *)root->state.factory_sha256,128)||
       !separate(virtual_block,sizeof(*virtual_block),base->policy,sizeof(*base->policy))||
       !separate(virtual_block,sizeof(*virtual_block),base->work,sizeof(*base->work))||
       base->bytes<516u||base->bytes>LN_N58_WAL_SNAPSHOT_MAX||
       !separate(virtual_block,sizeof(*virtual_block),base->wire,base->bytes)||
       !ln_n58_wal_policy_valid(base->policy)||base->usable!=root->state.usable||
       !ln_bytes_equal(base->policy->init_sha256,root->state.context_sha256,32)||
       !base->section[6]||base->size[6]!=base->usable||
       base->work->owner[t.virtual_block]!=base->section[6][t.virtual_block])return -1;
    uint16_t controls[3];
    for(unsigned i=0;i<3;i++){
        unsigned vb=ln_read_le16(init+64+2u*i);
        if(vb!=root->state.controls[i]||vb!=ln_read_le16(base->wire+72+2u*i))return -1;
        controls[i]=(uint16_t)vb;
    }
    uint16_t pb;
    if(!ln_n58_wal_baseline_physical(base,t.ce,t.virtual_block,&pb)||
       ln_n58_recovery_pins_protected(pins,t.ce,t.physical_block*128u))return -1;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
    if(!base->section[1]||base->size[1]!=4u*4112u||
       !ln_bytes_equal(init+208,(const uint8_t *)root->state.vfl_sha256,128)||
       ln_n58_initial_quarantine_replacement(&t,base->section[1]+4112u*t.ce,
           base->work->factory+t.ce,base->usable)!=pb)return -1;
    for(unsigned i=0;i<base->policy->units;i++)
        if(base->policy->unit[i].ce==t.ce&&base->policy->unit[i].block==t.physical_block)return -1;
    for(unsigned i=0;i<base->overlay.units;i++){
        struct ln_n58_wal_data_unit unit;
        if(!ln_n58_wal_state_unit(&base->overlay,i,&unit)||
           (unit.ce==t.ce&&unit.block==t.physical_block))return -1;
    }
    unsigned excluded=0;
#else
    unsigned matches=0;
    for(unsigned i=0;i<3;i++)if(controls[i]==t.virtual_block)matches++;
    if(matches!=1u||base->work->owner[t.virtual_block]!=1u||pb!=t.physical_block)return -1;
    unsigned excluded=t.virtual_block;
#endif
    unsigned count=ln_read_le32(init+60);
    for(unsigned i=0;i<count;i++){
        const uint8_t *u=init+512u+8u*i;
        if((excluded&&ln_read_le16(u+2)==excluded)||(u[4]==t.ce&&ln_read_le16(u)==t.physical_block))return -1;
    }
    if(!(base->flags&LN_N58_WAL_BASELINE_REFERENCES)||!base->section[9]||
       base->entries[9]!=LN_N58_INITIAL_QUARANTINE_REFERENCES||
       base->size[9]!=LN_N58_INITIAL_QUARANTINE_REFERENCES*4112u)return -1;
    uint32_t references[LN_N58_INITIAL_QUARANTINE_REFERENCES];
    for(unsigned i=0;i<LN_N58_INITIAL_QUARANTINE_REFERENCES;i++)
        references[i]=ln_read_le32(base->section[9]+4112u*i+4106u);
    unsigned alternate=ln_n58_initial_quarantine_alternate(controls,excluded,
        ln_read_le32(base->wire+56),references);
    if(!alternate)return -1;
    for(unsigned ce=0;ce<4;ce++){
        uint16_t physical;
        if(!ln_n58_wal_baseline_physical(base,ce,alternate,&physical)||
           (ce==t.ce&&physical==t.physical_block)||ln_n58_recovery_pins_protected(pins,ce,physical*128u))return -1;
    }
    /* The BASE decoder independently assigns every logical/log/free owner and
     * rejects DATA and metadata aliases against its three control groups. */
    *virtual_block=t.virtual_block;return LN_N58_INITIAL_QUARANTINE_REQUIRED;
}
