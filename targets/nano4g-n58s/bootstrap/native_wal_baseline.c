#include "native_wal_baseline.h"
#include "ftl_control.h"
#include "vfl_snapshot.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include <stddef.h>
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool all(const uint8_t *p,unsigned n,unsigned v){for(unsigned j=0;j<n;j++)if(p[j]!=v)return false;return true;}
static bool identity(const uint8_t *p){return !all(p,32,0)&&!all(p,32,255);}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool vfl_valid(const struct ln_n58_wal_policy *p,const uint8_t *r,const uint8_t *expected){
    const uint8_t *meta=r+4096;unsigned row=ln_read_le32(r+4106),blocks=p->context.recovery.blocks;
    if(!all(r+4110,2,255)||row<128u||row>=blocks*128u||(row&7u)||meta[8]||meta[9]!=0x80u||
       ln_read_le32(meta)!=ln_read_le32(r+4)||!ln_read_le32(r)||!ln_read_le32(r+4)||
       ln_read_le32(r+0x6da)!=0x10001u||ln_read_le16(r+0x696)!=p->context.usable)return false;
    unsigned pool=ln_read_le16(r+0x698),index=ln_read_le16(r+12),used=ln_read_le16(r+14);
    if(pool<p->context.usable||pool>=blocks||blocks-pool>820u||index>=4u||used<8u||used>128u||(used&7u)||
       used!=(row%128u)+8u||ln_read_le16(r+0x68eu+2u*index)!=row/128u)return false;
    for(unsigned n=0;n<4;n++){
        unsigned block=ln_read_le16(r+0x68eu+2u*n);
        if(!block||block>=blocks)return false;
        for(unsigned j=0;j<n;j++)if(block==ln_read_le16(r+0x68eu+2u*j))return false;
    }
    for(unsigned n=0;n<blocks-pool;n++){
        unsigned value=ln_read_le16(r+0x26+2u*n);
        if(value==0xfff0u||value==0xffffu)continue;
        if(value>=blocks)return false;
        for(unsigned j=0;j<n;j++)if(value==ln_read_le16(r+0x26+2u*j))return false;
    }
    uint32_t sum=0xaabbccdd,xor=0xaabbccdd;
    for(unsigned n=0;n<0x7f8;n+=4){uint32_t v=ln_read_le32(r+n);sum+=v;xor^=v;}
    if(sum!=ln_read_le32(r+0x7f8)||xor!=ln_read_le32(r+0x7fc))return false;
    uint8_t sha[32];digest(r,4110,sha);return equal(sha,expected,32);
}
static bool factory_view(const uint8_t *r,unsigned blocks,const uint8_t *expected,struct ln_n58_factory_bbt *out){
    unsigned record=ln_read_le32(r),row=ln_read_le32(r+4),bitmap=(blocks+7u)/8u;
    const uint8_t *h=r+8,*b=h+56;
    static const uint8_t magic[16]={'D','E','V','I','C','E','I','N','F','O','B','B','T',0,0,0};
    if(!record||record>=blocks||row/128u!=record||!equal(h,magic,16)||ln_read_le32(h+16)!=4u||
       ln_read_le32(h+52)!=bitmap||(b[0]&1u)||!equal(b+bitmap,expected,32))return false;
    *out=(struct ln_n58_factory_bbt){.blocks=blocks,.bitmap_bytes=bitmap,.record_block=record};
    bool ended=false,listed=false;
    for(unsigned n=0;n<8;n++){
        unsigned block=ln_read_le32(h+20+4u*n);
        if(block==UINT32_MAX){ended=true;continue;}
        if(ended||!block||block>=blocks||(b[block>>3]&(1u<<(block&7u))))return false;
        for(unsigned j=0;j<n;j++)if(ln_read_le32(h+20+4u*j)==block)return false;
        if(block==record)listed=true;
        out->reserved_count++;
    }
    if(!listed||!out->reserved_count)return false;
    for(unsigned n=0;n<56;n++)out->header[n]=h[n];
    for(unsigned n=0;n<bitmap;n++)out->bitmap[n]=b[n];
    for(unsigned n=0;n<blocks;n++)if(!(b[n>>3]&(1u<<(n&7u))))out->excluded_count++;
    out->seal=ln_crc32((const uint8_t *)out,offsetof(struct ln_n58_factory_bbt,seal));return true;
}
static bool resolve_block(const struct ln_n58_wal_baseline *v,unsigned ce,unsigned vb,
    const struct ln_n58_recovery_pins *pins,unsigned *out){
    if(ce>=4u||vb>=v->usable)return false;
    const uint8_t *r=v->section[1]+4112u*ce;
    unsigned pool=ln_read_le16(r+0x698),blocks=v->policy->context.recovery.blocks,pb=vb;
    /* The block either keeps its number or moves into the spare pool. */
    if(pins&&!ln_n58_recovery_pins_protected(pins,ce,vb*128u)&&
       pool<blocks&&blocks==pins->physical_blocks&&
       ln_bytes_zero(pins->blocks[ce]+pool/8u,(blocks+7u)/8u-pool/8u))return false;
    unsigned slots=blocks-pool;
    for(unsigned n=0;n<slots;n++)if(ln_read_le16(r+0x26+2u*n)==vb){pb=pool+n;break;}
    if(pins&&!ln_n58_recovery_pins_protected(pins,ce,pb*128u))return false;
    /* For an unchanged block below the pool the first scan already proved
     * it does not occur in the table. */
    if(pb!=vb||vb>=pool)for(unsigned n=0;n<slots;n++){
        unsigned value=ln_read_le16(r+0x26+2u*n);
        if(value==pb||(value==0xffffu&&pool+n==pb))return false;
    }
    if(!pb||pb>=blocks)return false;
    for(unsigned n=0;n<4;n++)if(ln_read_le16(r+0x68eu+2u*n)==pb)return false;
    *out=pb;return true;
}
static bool mapped_block(const struct ln_n58_wal_baseline *v,unsigned ce,unsigned vb,
    const struct ln_n58_recovery_pins *pins,unsigned *out){
    unsigned pb;
    if(!resolve_block(v,ce,vb,pins,&pb)||ln_n58_factory_bbt_excluded(v->work->factory+ce,pb))return false;
    *out=pb;return true;
}
static bool physical(const struct ln_n58_wal_baseline *v,unsigned ce,unsigned vb,unsigned *out){
    return mapped_block(v,ce,vb,0,out);
}
bool ln_n58_wal_baseline_group_pinned(const struct ln_n58_wal_baseline *v,
    const struct ln_n58_recovery_pins *pins,unsigned vb){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->policy,sizeof(*v->policy))||
       !span(v->work,sizeof(*v->work))||!span(v->wire,v->bytes))return false;
    for(unsigned ce=0;ce<4u;ce++){
        unsigned block;
        if(mapped_block(v,ce,vb,pins,&block))return true;
    }
    return false;
}
static const uint8_t *log_entry(const struct ln_n58_wal_baseline *v,unsigned n){return v->section[4]+n*(4u+6u*512u);}
bool ln_n58_wal_baseline_physical(const struct ln_n58_wal_baseline *v,
    unsigned ce,unsigned vb,uint16_t *out){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->policy,sizeof(*v->policy))||
       !span(v->work,sizeof(*v->work))||!span(v->wire,v->bytes)||
       !separate(v,sizeof(*v),out,sizeof(*out))||!separate(v->wire,v->bytes,out,sizeof(*out))||
       !separate(v->work,sizeof(*v->work),out,sizeof(*out))||
       !separate(v->policy,sizeof(*v->policy),out,sizeof(*out))||((uintptr_t)out&1u))return false;
    unsigned block;if(!physical(v,ce,vb,&block))return false;*out=(uint16_t)block;return true;
}
static unsigned log_offset(const uint8_t *log,unsigned page){return ln_read_le16(log+4+2u*page);}
static uint32_t log_sequence(const uint8_t *log,unsigned page){return ln_read_le32(log+4+1024u+4u*page);}
static bool ownership(struct ln_n58_wal_baseline *v,const uint8_t *init,struct ln_n58_wal_baseline_work *w){
    for(unsigned n=0;n<v->usable;n++)w->owner[n]=0;
    for(unsigned n=0;n<3;n++){
        unsigned vb=ln_read_le16(v->wire+72+2u*n);if(!vb||vb>=v->usable||w->owner[vb])return false;w->owner[vb]=1;
    }
    uint32_t maximum=ln_read_le32(v->section[0]+4);
    for(unsigned n=0;n<v->logical;n++){
        unsigned observed=ln_read_le16(v->section[3]+6u*n),reserved=ln_read_le16(v->section[5]+2u*n);
        uint32_t sequence=ln_read_le32(v->section[3]+6u*n+2);
        if(reserved>=v->usable||w->owner[reserved]||(observed!=0xffffu&&observed!=reserved)||
           (observed==0xffffu&&sequence))return false;
        if(observed!=0xffffu&&sequence>maximum)maximum=sequence;
        w->owner[reserved]=2;
    }
    unsigned live=0;
    for(unsigned n=0;n<v->logs;n++){
        const uint8_t *log=log_entry(v,n);unsigned vb=ln_read_le16(log),logical=ln_read_le16(log+2),winning=0;
        if(vb>=v->usable||logical>=v->logical)return false;
        for(unsigned j=0;j<n;j++)if(ln_read_le16(log_entry(v,j))==vb)return false;
        for(unsigned page=0;page<512;page++){
            unsigned offset=log_offset(log,page);uint32_t sequence=log_sequence(log,page);
            if(offset==0xffffu){if(sequence)return false;continue;}
            if(offset>=512u||sequence>v->sequence)return false;
            for(unsigned j=0;j<page;j++)if(log_offset(log,j)==offset)return false;
            if(sequence>maximum)maximum=sequence;
            unsigned base=ln_read_le16(v->section[3]+6u*logical);uint32_t best=ln_read_le32(v->section[3]+6u*logical+2);
            bool current=base==0xffffu||sequence>best;
            if(base!=0xffffu&&sequence==best)return false;
            for(unsigned j=0;j<v->logs;j++)if(j!=n){
                const uint8_t *other=log_entry(v,j);
                if(ln_read_le16(other+2)==logical&&log_offset(other,page)!=0xffffu){
                    uint32_t other_sequence=log_sequence(other,page);
                    if(sequence==other_sequence)return false;
                    if(other_sequence>sequence)current=false;
                }
            }
            if(current)winning++;
        }
        if(winning){if(w->owner[vb])return false;w->owner[vb]=3;live++;}
    }
    if(maximum!=v->sequence||live>17u||v->free_count+live!=20u)return false;
    for(unsigned n=0;n<v->free_count;n++){
        unsigned vb=ln_read_le16(v->section[7]+2u*n);
        if(!vb||vb>=v->usable||w->owner[vb]||(n&&ln_read_le16(v->section[7]+2u*(n-1))>=vb))return false;
        w->owner[vb]=4; /* Mark supplied free inventory before exact comparison. */
    }
    for(unsigned n=0;n<v->usable;n++){
        if(!w->owner[n])return false;
        if(w->owner[n]==4)w->owner[n]=0;
        if(w->owner[n]!=v->section[6][n])return false;
    }
    for(unsigned n=0;n<ln_read_le32(init+60);n++){
        const uint8_t *unit=init+512+8u*n;
        if(unit[5]==LN_N58_CONTEXT_METADATA){
            unsigned vb=ln_read_le16(unit+2),pb;
            if(vb>=v->usable||w->owner[vb]||!physical(v,unit[4],vb,&pb)||pb!=ln_read_le16(unit))return false;
        }
    }
    return true;
}
static void mapping_digest(const struct ln_n58_wal_baseline *v,uint8_t out[32]){
    static const uint8_t domain[]={'L','N','N','4','B','M','P','1'};
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);ln_sha256_update(&h,v->wire,512);
    for(unsigned n=0;n<12;n++)if(n!=8u&&v->size[n])ln_sha256_update(&h,v->section[n],v->size[n]);
    ln_sha256_finish(&h,out);
}
bool ln_n58_wal_baseline_overlay(const struct ln_n58_wal_baseline *v,const struct ln_n58_recovery_pins *pins,
    const uint8_t *wire,unsigned bytes,struct ln_n58_wal_state_view *out){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->work,sizeof(*v->work))||
       !separate(v,sizeof(*v),out,sizeof(*out))||!separate(v->wire,v->bytes,out,sizeof(*out))||
       !separate(v->work,sizeof(*v->work),out,sizeof(*out))||!separate(wire,bytes,out,sizeof(*out))||
       !separate(v->policy,sizeof(*v->policy),out,sizeof(*out))||
       !separate(pins,sizeof(*pins),out,sizeof(*out))||((uintptr_t)out&3u))return false;
    struct ln_n58_wal_state_view overlay;
    if(!ln_n58_wal_state_decode(v->policy,pins,v->sequence,v->mapping_sha256,wire,bytes,&overlay))return false;
    /* Live groups have one unit on each chip and decode orders rows by chip.
     * This synchronous scan can check a chip's factory seal for all its rows. */
    uint16_t blocks[LN_N58_WAL_UNITS/4u];
    unsigned per_chip=overlay.units/4u;
    if(overlay.units%4u||per_chip>sizeof(blocks)/sizeof(blocks[0]))return false;
    for(unsigned ce=0;ce<4u;ce++){
        for(unsigned n=0;n<per_chip;n++){
            struct ln_n58_wal_data_unit unit;unsigned pb;
            if(!ln_n58_wal_state_unit(&overlay,ce*per_chip+n,&unit)||unit.ce!=ce||unit.phase==LN_N58_WAL_DATA_RETIRED||
               unit.virtual_block>=v->usable||v->section[6][unit.virtual_block]||
               !resolve_block(v,ce,unit.virtual_block,0,&pb)||pb!=unit.block)return false;
            blocks[n]=unit.block;
        }
        if(ln_n58_factory_bbt_any_excluded(v->work->factory+ce,blocks,per_chip))return false;
    }
    *out=overlay;return true;
}
bool ln_n58_wal_baseline_decode(const struct ln_n58_wal_policy *p,const uint8_t *init,const struct ln_n58_recovery_pins *pins,
    const uint8_t *wire,unsigned bytes,struct ln_n58_wal_baseline_work *w,struct ln_n58_wal_baseline *out){
    if(bytes<516u||bytes>LN_N58_WAL_SNAPSHOT_MAX||(((uintptr_t)p|(uintptr_t)pins|(uintptr_t)w|(uintptr_t)out)&3u))return false;
    const void *a[]={p,init,pins,wire,w,out};const unsigned sizes[]={sizeof(*p),4096,sizeof(*pins),bytes,sizeof(*w),sizeof(*out)};
    for(unsigned n=0;n<6;n++)for(unsigned j=0;j<n;j++)if(!separate(a[n],sizes[n],a[j],sizes[j]))return false;
    static const uint8_t magic[]={'L','N','N','4','W','B','S','1'};
    if(!ln_n58_wal_policy_valid(p)||!ln_n58_context_validate(&p->context,init,p->init_sha256)||
       ln_read_le32(init+20)!=LN_N58_CONTEXT_INIT||!equal(wire,magic,8)||ln_read_le32(wire+8)!=1u||
       ln_read_le32(wire+12)!=512u||ln_read_le32(wire+16)!=bytes||ln_read_le32(wire+20)!=4u||
       ln_read_le32(wire+24)!=p->context.recovery.blocks||
       (ln_read_le32(wire+28)!=4224u&&ln_read_le32(wire+28)!=4314u)||
       ln_read_le32(wire+32)!=p->context.usable||ln_read_le32(wire+36)!=512u||
       ln_read_le32(wire+40)!=p->context.usable-23u||!ln_read_le32(wire+64)||ln_read_le32(wire+64)==UINT32_MAX||
       (ln_read_le32(wire+68)&~3u)||!all(wire+78,2,255)||!all(wire+84,12,255)||
       !equal(wire+96,init+464,32)||!equal(wire+128,p->init_sha256,32)||
       !equal(wire+160,p->context.recovery.installation_id,32)||!equal(wire+192,p->context.recovery.mount_nonce,32)||
       !equal(wire+224,p->context.recovery.image_sha256,32)||!identity(wire+256)||!equal(wire+288,init+176,32)||
       ln_read_le32(wire+bytes-4u)!=ln_crc32(wire,bytes-4u))return false;
    struct ln_n58_wal_policy actual;
    if(!ln_n58_wal_policy_build(&p->context,init,p->init_sha256,&actual)||!equal(&actual,p,sizeof(actual)))return false;
    struct ln_n58_wal_baseline v={.wire=wire,.policy=p,.work=w,.bytes=bytes,.usable=p->context.usable,
        .logical=p->context.usable-23u,.logs=ln_read_le32(wire+44),.free_count=ln_read_le32(wire+48),
        .sequence=ln_read_le32(wire+60),.flags=ln_read_le32(wire+68)};
    if(v.logs>18u||!v.free_count||v.free_count>20u||v.sequence<ln_read_le32(init+56)||v.sequence==UINT32_MAX)return false;
    uint32_t cursor=512,bitmap=(p->context.recovery.blocks+7u)/8u;
    for(unsigned n=0;n<12;n++){
        const uint8_t *d=wire+320+16u*n;unsigned offset=ln_read_le32(d+4),size=ln_read_le32(d+8),count=ln_read_le32(d+12);
        if(ln_read_le32(d)!=n+1u||offset!=cursor||cursor>bytes-4u||size>bytes-4u-cursor)return false;
        v.section[n]=wire+cursor;v.size[n]=size;v.entries[n]=count;
        uint32_t end=cursor+size,next=(end+3u)&~3u;
        if(next>bytes-4u||!all(wire+end,next-end,255))return false;cursor=next;
    }
    if(cursor+4u!=bytes)return false;
    unsigned expected_sizes[]={4096,4u*4112u,4u*(96u+bitmap),6u*v.logical,(4u+6u*512u)*v.logs,
        2u*v.logical,v.usable,2u*v.free_count,v.size[8],v.size[9],0,0};
    unsigned expected_counts[]={1,4,4,v.logical,v.logs,v.logical,v.usable,v.free_count,v.entries[8],v.entries[9],0,0};
    for(unsigned n=0;n<12;n++)if(v.size[n]!=expected_sizes[n]||v.entries[n]!=expected_counts[n])return false;
    if(v.size[8]!=ln_n58_wal_state_bytes(v.entries[8]))return false;
#ifdef LINNET_N58_DEVICE_VFL
    if(!pins->complete||pins->banks!=4u||pins->physical_blocks!=p->context.recovery.blocks)return false;
#endif
    for(unsigned ce=0;ce<4;ce++){
        if((wire[80+ce]!=13u&&wire[80+ce]!=26u)||10u+8u*(512u+wire[80+ce])>ln_read_le32(wire+28)||
           !vfl_valid(p,v.section[1]+4112u*ce,init+208+32u*ce)||
           !factory_view(v.section[2]+(96u+bitmap)*ce,p->context.recovery.blocks,init+336+32u*ce,w->factory+ce))return false;
#ifdef LINNET_N58_DEVICE_VFL
        if(!ln_n58_factory_bbt_pins_valid(w->factory+ce,pins->blocks[ce])||
           !ln_n58_vfl_media_layout(v.section[1]+4112u*ce,pins->physical_blocks,v.usable,pins->blocks[ce]))return false;
#endif
    }
    uint32_t low=UINT32_MAX,high=0;
    for(unsigned ce=0;ce<4;ce++){uint32_t n=ln_read_le32(v.section[1]+4112u*ce);if(n<low)low=n;if(n>high)high=n;}
    if(high-low>=0x80000000u)return false;
    struct ln_n58_ftl_control control={.phase=1,.usable=v.usable,.pages=512,.scanned=1536,.have_commit=1,
        .commit_usn=ln_read_le32(wire+52),.commit_page=ln_read_le32(wire+56),.latest_type=0x43,.context=(uint8_t *)v.section[0]};
    control.latest_usn=control.commit_usn;control.latest_page=control.commit_page;
    if(!control.commit_usn||control.commit_usn==UINT32_MAX||control.commit_usn!=ln_read_le32(init+52)||
       control.commit_usn!=ln_read_le32(v.section[0])||control.commit_page!=ln_read_le32(v.section[0]+0x318))return false;
    bool control_member=false;
    for(unsigned n=0;n<3;n++){
        unsigned vb=ln_read_le16(wire+72+2u*n);control.controls[n]=(uint16_t)vb;
        if(vb!=ln_read_le16(init+64+2u*n))return false;
        if(control.commit_page/512u==vb)control_member=true;
        for(unsigned ce=0;ce<4;ce++)if(ln_read_le32(v.section[1]+4112u*ce)==high&&
            ln_read_le16(v.section[1]+4112u*ce+0x69a+2u*n)!=vb)return false;
    }
    if(!control_member)return false;
    uint8_t sha[32];digest(v.section[0],4096,sha);if(!equal(sha,init+176,32))return false;
    ln_n58_ftl_control_finish(&control);if(control.phase!=2u&&control.phase!=3u)return false;
    unsigned references=ln_n58_ftl_control_reference_count(&control);
    if(v.flags&LN_N58_WAL_BASELINE_REFERENCES){
        if(v.entries[9]!=references||v.size[9]!=references*4112u)return false;
        for(unsigned n=0;n<references;n++){
            uint32_t page;unsigned type,part;const uint8_t *r=v.section[9]+4112u*n,*meta=r+4096;
            if(!ln_n58_ftl_control_reference(&control,n,&page,&type,&part)||ln_read_le32(r+4106)!=page||
               !all(r+4110,2,255)||meta[8]!=255u||meta[9]!=type||ln_read_le32(meta+4)!=(0xffff0000u|part)||
               ln_read_le32(meta)<control.commit_usn||ln_read_le32(meta)-control.commit_usn>=0x80000000u)return false;
            for(unsigned j=0;j<n;j++)if(ln_read_le32(v.section[9]+4112u*j+4106)==page)return false;
        }
    }else if(v.size[9]||v.entries[9])return false;
    if(!ownership(&v,init,w))return false;
    mapping_digest(&v,v.mapping_sha256);
    struct ln_n58_wal_state_view overlay;
    if(!ln_n58_wal_baseline_overlay(&v,pins,v.section[8],v.size[8],&overlay))return false;
    v.overlay=overlay;
    *out=v;return true;
}
static bool lookup(const struct ln_n58_wal_baseline *v,uint32_t lpn,struct ln_n58_wal_baseline_source *out,
    const uint32_t *required_sequence){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!separate(v,sizeof(*v),out,sizeof(*out))||
       !separate(v->wire,v->bytes,out,sizeof(*out))||!separate(v->work,sizeof(*v->work),out,sizeof(*out))||
       !separate(v->policy,sizeof(*v->policy),out,sizeof(*out))||
       ((uintptr_t)out&3u)||lpn>=v->logical*512u)return false;
    unsigned logical=lpn/512u,page=lpn%512u,selected=ln_read_le16(v->section[3]+6u*logical);
    uint32_t sequence=ln_read_le32(v->section[3]+6u*logical+2);
    for(unsigned n=0;n<v->logs;n++){
        const uint8_t *log=log_entry(v,n);unsigned offset=log_offset(log,page);
        if(ln_read_le16(log+2)==logical&&offset!=0xffffu&&(selected==0xffffu||log_sequence(log,page)>sequence)){
            selected=ln_read_le16(log);sequence=log_sequence(log,page);
        }
    }
    if(selected==0xffffu||(required_sequence&&sequence!=*required_sequence))return false;
    /* Resolve the winning offset only after the winner is fixed. */
    unsigned physical_page=lpn%512u;
    for(unsigned n=0;n<v->logs;n++){
        const uint8_t *log=log_entry(v,n);
        if(ln_read_le16(log)==selected&&ln_read_le16(log+2)==logical&&log_offset(log,lpn%512u)!=0xffffu&&
           log_sequence(log,lpn%512u)==sequence)physical_page=log_offset(log,lpn%512u);
    }
    unsigned ce=physical_page&3u,pb;
    if(!physical(v,ce,selected,&pb))return false;
    *out=(struct ln_n58_wal_baseline_source){.lpn=lpn,.sequence=sequence,.row=pb*128u+physical_page/4u,
        .virtual_block=(uint16_t)selected,.page=(uint16_t)physical_page,.ce=(uint8_t)ce,
        .closed=selected==ln_read_le16(v->section[3]+6u*logical)};return true;
}
bool ln_n58_wal_baseline_lookup(const struct ln_n58_wal_baseline *v,uint32_t lpn,struct ln_n58_wal_baseline_source *out){
    return lookup(v,lpn,out,0);
}
bool ln_n58_wal_baseline_matches_sequence(const struct ln_n58_wal_baseline *v,uint32_t lpn,uint32_t sequence){
    struct ln_n58_wal_baseline_source source;
    return lookup(v,lpn,&source,&sequence);
}
bool ln_n58_wal_baseline_original(const struct ln_n58_wal_baseline *v,const uint8_t *init){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||!span(v->policy,sizeof(*v->policy))||
       !ln_n58_wal_policy_valid(v->policy)||!span(v->wire,v->bytes)||
       v->bytes<516u||v->bytes>LN_N58_WAL_SNAPSHOT_MAX||v->usable!=v->policy->context.usable||
       v->logical!=v->usable-23u||v->logs>18u||!v->free_count||v->free_count>20u||
       (v->flags&LN_N58_WAL_BASELINE_CHANGED)||
       !ln_n58_context_original_admission(&v->policy->context,init,v->policy->init_sha256))return false;
    const uint8_t *e=init+LN_N58_CONTEXT_ADMISSION_OFFSET;
    if(ln_read_le32(e+32)!=ln_read_le32(v->wire+28)||ln_read_le32(e+60)!=v->free_count||
       ln_read_le32(e+48)!=ln_read_le32(v->wire+52)||ln_read_le32(e+52)!=ln_read_le32(v->wire+56)||
       ln_read_le32(e+56)!=v->sequence||v->overlay.sequence!=v->sequence||
       !equal(e+64,v->wire+72,6)||!equal(e+72,v->wire+80,4)||!equal(e+112,v->wire+256,32))return false;
    for(unsigned ce=0;ce<4;ce++){
        const uint8_t *f=v->section[2]+(96u+(v->policy->context.recovery.blocks+7u)/8u)*ce;
        if(ln_read_le32(e+432+4u*ce)!=ln_read_le32(v->section[1]+4112u*ce+4106)||
           ln_read_le32(e+448+4u*ce)!=ln_read_le32(f+4))return false;
    }
    for(unsigned n=0;n<v->free_count;n++){
        const uint8_t *u=e+464+12u*n;unsigned vb=ln_read_le16(u);
        if(vb!=ln_read_le16(v->section[7]+2u*n))return false;
        for(unsigned ce=0;ce<4;ce++){
            unsigned pb;if(!physical(v,ce,vb,&pb)||pb!=ln_read_le16(u+4+2u*ce))return false;
        }
    }
    for(unsigned n=0;n<v->overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_state_unit(&v->overlay,n,&u)||u.phase!=LN_N58_WAL_DATA_ERASE||u.append)return false;
        for(unsigned j=0;j<16;j++)if(u.committed[j])return false;
    }
    uint8_t sha[32];digest(v->section[0],4096,sha);if(!equal(sha,e+80,32))return false;
    static const uint8_t domain[]={'L','N','N','4','M','A','P','2'};
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,domain,8);ln_sha256_update(&h,e+16,64);
    /* BASE stores interleaved block/sequence tuples; ADM1 hashes the two
     * original arrays independently. Serialize canonical little-endian bytes. */
    uint8_t chunk[128];
    for(unsigned which=0;which<2;which++){
        unsigned width=which?4u:2u,offset=which?2u:0u,used=0;
        for(unsigned n=0;n<v->logical;n++){
            for(unsigned j=0;j<width;j++)chunk[used++]=v->section[3][6u*n+offset+j];
            if(used==sizeof(chunk)){ln_sha256_update(&h,chunk,used);used=0;}
        }
        if(used)ln_sha256_update(&h,chunk,used);
    }
    uint8_t count[4];ln_write_le32(count,v->logs);ln_sha256_update(&h,count,4);
    ln_sha256_update(&h,v->section[4],v->size[4]);ln_sha256_update(&h,v->section[5],v->size[5]);
    ln_sha256_update(&h,v->section[6],v->size[6]);ln_sha256_update(&h,e+464,12u*v->free_count);
    ln_sha256_finish(&h,sha);return equal(sha,e+112,32);
}
unsigned ln_n58_wal_baseline_fold(const struct ln_n58_wal_baseline *v,const struct ln_n58_recovery_pins *pins,
    const uint8_t *init,const uint8_t *wire,unsigned bytes,struct ln_n58_wal_baseline_work *w,
    uint8_t *out,unsigned capacity){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||((uintptr_t)w&3u)||
       !capacity||capacity>LN_N58_WAL_SNAPSHOT_MAX)return 0;
    const void *in[]={v,v->wire,v->policy,v->work,pins,init,wire};
    const unsigned n[]={sizeof(*v),v->bytes,sizeof(*v->policy),sizeof(*v->work),sizeof(*pins),4096,bytes};
    if(!separate(w,sizeof(*w),out,capacity))return 0;
    for(unsigned j=0;j<7;j++)if(!separate(w,sizeof(*w),in[j],n[j])||!separate(out,capacity,in[j],n[j]))return 0;
    struct ln_n58_wal_state_view overlay;
    if(!ln_n58_wal_baseline_overlay(v,pins,wire,bytes,&overlay)||
       !ln_n58_context_validate(&v->policy->context,init,v->policy->init_sha256))return 0;
    unsigned cursor=512,offsets[12];
    for(unsigned j=0;j<12;j++){
        unsigned size=j==8u?bytes:v->size[j];offsets[j]=cursor;
        if(size>LN_N58_WAL_SNAPSHOT_MAX-cursor)return 0;
        cursor=(cursor+size+3u)&~3u;
    }
    if(cursor>LN_N58_WAL_SNAPSHOT_MAX-4u||cursor+4u>capacity)return 0;
    unsigned length=cursor+4u;
    for(unsigned j=0;j<length;j++)out[j]=255;
    for(unsigned j=0;j<512;j++)out[j]=v->wire[j];
    ln_write_le32(out+16,length);
    for(unsigned j=0;j<12;j++){
        unsigned size=j==8u?bytes:v->size[j];const uint8_t *source=j==8u?wire:v->section[j];
        uint8_t *d=out+320+16u*j;
        ln_write_le32(d+4,offsets[j]);ln_write_le32(d+8,size);ln_write_le32(d+12,j==8u?overlay.units:v->entries[j]);
        for(unsigned k=0;k<size;k++)out[offsets[j]+k]=source[k];
    }
    struct ln_n58_wal_baseline folded={.wire=out};
    for(unsigned j=0;j<12;j++){folded.section[j]=out+offsets[j];folded.size[j]=j==8u?bytes:v->size[j];}
    uint8_t sha[32];mapping_digest(&folded,sha);
    uint8_t *state=out+offsets[8];for(unsigned j=0;j<32;j++)state[32+j]=sha[j];
    ln_write_le32(state+bytes-4u,ln_crc32(state,bytes-4u));
    ln_write_le32(out+length-4u,ln_crc32(out,length-4u));
    struct ln_n58_wal_baseline decoded;
    return ln_n58_wal_baseline_decode(v->policy,init,pins,out,length,w,&decoded)?length:0;
}

unsigned ln_n58_wal_baseline_references(const struct ln_n58_wal_baseline *v,
    const struct ln_n58_recovery_pins *pins,const uint8_t *init,const uint8_t *refs,
    unsigned count,struct ln_n58_wal_baseline_work *w,uint8_t *out,unsigned capacity){
    if(!span(v,sizeof(*v))||((uintptr_t)v&3u)||((uintptr_t)w&3u)||
       !capacity||capacity>LN_N58_WAL_SNAPSHOT_MAX||!count||count>108u||
       (v->flags&LN_N58_WAL_BASELINE_REFERENCES)||v->size[9]||v->size[10]||v->size[11]||
       v->entries[9]||v->entries[10]||v->entries[11]||v->bytes<516u)return 0;
    unsigned added=count*4112u;
    if(added>LN_N58_WAL_SNAPSHOT_MAX||v->bytes>LN_N58_WAL_SNAPSHOT_MAX-added||v->bytes+added>capacity)return 0;
    const void *in[]={v,v->wire,v->policy,v->work,pins,init,refs};
    const unsigned sizes[]={sizeof(*v),v->bytes,sizeof(*v->policy),sizeof(*v->work),sizeof(*pins),4096,added};
    if(!separate(w,sizeof(*w),out,capacity))return 0;
    for(unsigned n=0;n<7;n++){
        if(!(n==3u&&w==v->work)&&!separate(w,sizeof(*w),in[n],sizes[n]))return 0;
        if(n==6u&&refs==out+v->bytes-4u)continue;
        if(!separate(out,capacity,in[n],sizes[n]))return 0;
    }
    /* Revalidate every field in the retained view before following its section
     * pointers. The caller cannot substitute a hand-built partial view. */
    struct ln_n58_wal_baseline checked;
    if(!ln_n58_wal_baseline_decode(v->policy,init,pins,v->wire,v->bytes,w,&checked))return 0;
    if(v->bytes!=checked.bytes||v->flags!=checked.flags)return 0;
    for(unsigned n=0;n<12;n++)if(v->section[n]!=checked.section[n]||v->size[n]!=checked.size[n]||
        v->entries[n]!=checked.entries[n])return 0;
    unsigned length=v->bytes+added,at=v->bytes-4u;
    for(unsigned n=0;n<v->bytes-4u;n++)out[n]=v->wire[n];
    for(unsigned n=0;n<added;n++)out[at+n]=refs[n];
    ln_write_le32(out+16,length);ln_write_le32(out+68,v->flags|LN_N58_WAL_BASELINE_REFERENCES);
    ln_write_le32(out+320+16u*9u+4u,at);ln_write_le32(out+320+16u*9u+8u,added);
    ln_write_le32(out+320+16u*9u+12u,count);
    for(unsigned n=10;n<12;n++)ln_write_le32(out+320+16u*n+4u,length-4u);
    struct ln_n58_wal_baseline final={.wire=out};
    for(unsigned n=0;n<12;n++){
        const uint8_t *d=out+320+16u*n;final.section[n]=out+ln_read_le32(d+4);final.size[n]=ln_read_le32(d+8);
    }
    uint8_t sha[32];mapping_digest(&final,sha);
    uint8_t *overlay=(uint8_t *)final.section[8];
    for(unsigned n=0;n<32;n++)overlay[32+n]=sha[n];
    ln_write_le32(overlay+final.size[8]-4u,ln_crc32(overlay,final.size[8]-4u));
    ln_write_le32(out+length-4u,ln_crc32(out,length-4u));
    return ln_n58_wal_baseline_decode(v->policy,init,pins,out,length,w,&checked)?length:0;
}
