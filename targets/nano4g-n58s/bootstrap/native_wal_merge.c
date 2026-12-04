/* Original native baseline reservation swap; serialization only. */
#include "native_wal_merge.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool group(const struct ln_n58_wal_baseline *v,const struct ln_n58_recovery_pins *pins,
    unsigned vb,uint16_t out[4]){
    for(unsigned ce=0;ce<4;ce++)if(!ln_n58_wal_baseline_physical(v,ce,vb,out+ce)||
        ln_n58_recovery_pins_protected(pins,ce,(uint32_t)out[ce]*128u))return false;
    return true;
}
static bool retained_group(const struct ln_n58_wal_baseline *v,const struct ln_n58_recovery_pins *pins,
    unsigned vb,uint16_t out[4],bool *pinned){
    *pinned=false;
    for(unsigned ce=0;ce<4;ce++){
        if(!ln_n58_wal_baseline_physical(v,ce,vb,out+ce))return false;
        if(ln_n58_recovery_pins_protected(pins,ce,(uint32_t)out[ce]*128u))*pinned=true;
    }
    return true;
}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_merge_replace_target(const struct ln_n58_wal_data *d,unsigned logical,unsigned *target,bool *preserve){
    if(!span(d,sizeof(*d))||((uintptr_t)d&3u)||!span(d->base,sizeof(*d->base))||
       !span(d->base->policy,sizeof(*d->base->policy))||!span(d->base->work,sizeof(*d->base->work))||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||!separate(target,sizeof(*target),preserve,sizeof(*preserve))||
       ((uintptr_t)target&3u))return false;
    const struct ln_n58_wal_baseline *v=d->base;
    const void *inputs[]={d,v,v->wire,v->policy,v->work,d->pins,d->init,d->overlay.wire,d->source,d->work,d->entry};
    const unsigned sizes[]={sizeof(*d),sizeof(*v),v->bytes,sizeof(*v->policy),sizeof(*v->work),sizeof(*d->pins),
        4096u,d->overlay.bytes,sizeof(*d->source),sizeof(*d->work),d->slots*sizeof(*d->entry)};
    for(unsigned n=0;n<11;n++)if(!separate(target,sizeof(*target),inputs[n],sizes[n])||
        !separate(preserve,sizeof(*preserve),inputs[n],sizes[n]))return false;
    unsigned first=v->policy->context.media_first_page,pages=v->policy->context.media_pages;
    if(logical>=v->logical||logical>UINT32_MAX/512u||logical*512u<first||
       pages<512u||logical*512u-first>pages-512u||v->logical>8192u||v->usable>8192u||v->logs>18u||
       v->size[5]!=2u*v->logical||v->size[4]!=3076u*v->logs||!span(v->section[5],v->size[5])||
       (v->logs&&!span(v->section[4],v->size[4])))return false;
    unsigned reserve=ln_n58_wal_data_merge_reserve(d);
    if(reserve==UINT32_MAX||!ln_n58_wal_data_inventory_current(d))return false;
    uint16_t physical[4];bool keep=false;unsigned returned=0;
    for(unsigned i=0;i<=v->logs;i++){
        unsigned vb=i?ln_read_le16(v->section[4]+3076u*(i-1u)):ln_read_le16(v->section[5]+2u*logical);
        if(i&&ln_read_le16(v->section[4]+3076u*(i-1u)+2u)!=logical)continue;
        if(vb>=v->usable)return false;
        if(i&&v->work->owner[vb]!=3u)continue;
        bool pinned;
        if(!retained_group(v,d->pins,vb,physical,&pinned))return false;
        if(pinned)keep=true;else returned++;
    }
    if(keep&&(!d->merge_full_budget||d->merge_reserve_groups!=d->merge_pin_groups+1u||
       d->overlay.units+4u*returned<12u))return false;
    *target=reserve;*preserve=keep;return true;
}
static unsigned refill_candidates(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w){
    unsigned count=0;
    /* Removing some committed entries does not reclaim a unit. Count its
     * consumed pages only when all live entries belong to the same group.
     * This is a ranking hint; no page or unit is granted by this count. */
    for(unsigned unit=0;unit<d->overlay.units;unit++){
        const struct ln_n58_wal_data_unit *u=&d->unit[unit];
        unsigned consumed=d->physical_high_water[unit];
        if(!consumed||consumed>128u||u->phase!=LN_N58_WAL_DATA_ACTIVE||
           u->append>128u||(d->unreadable[unit/32u]&(1u<<(unit%32u))))continue;
        unsigned logical=UINT32_MAX;
        for(unsigned page=0;page<128u;page++){
            unsigned lpn=d->entry[unit*128u+page].lpn;
            if(lpn==UINT32_MAX)continue;
            unsigned group_number=lpn/512u;
            if(logical!=UINT32_MAX&&group_number!=logical){logical=UINT32_MAX;break;}
            logical=group_number;
        }
        if(logical==UINT32_MAX)continue;
        if(consumed<u->append)consumed=u->append;
        unsigned i=0;
        while(i<count&&w->refill[i].logical!=logical)i++;
        if(i==count){w->refill[count].logical=(uint16_t)logical;w->refill[count].pages=0;count++;}
        w->refill[i].pages+=(uint16_t)consumed;
    }
    return count;
}
#endif
static bool choose(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w,
    unsigned *logical,unsigned *target,bool retain,bool legacy,bool refill){
    if(!span(d,sizeof(*d))||!span(d->base,sizeof(*d->base))||((uintptr_t)w&3u)||
       (((uintptr_t)logical|(uintptr_t)target)&3u)||
       !separate(w,sizeof(*w),logical,sizeof(*logical))||!separate(w,sizeof(*w),target,sizeof(*target))||
       !separate(logical,sizeof(*logical),target,sizeof(*target)))return false;
    const struct ln_n58_wal_baseline *v=d->base;
    if(!v->logical||v->logical>sizeof(w->baseline.owner)||v->logs>18u||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS)return false;
    const void *inputs[]={d,v,v->wire,v->policy,v->work,d->pins,d->init,d->overlay.wire,d->source,d->work,d->entry};
    const unsigned sizes[]={sizeof(*d),sizeof(*v),v->bytes,sizeof(*v->policy),sizeof(*v->work),sizeof(*d->pins),4096,
        d->overlay.bytes,sizeof(*d->source),sizeof(*d->work),d->slots*sizeof(*d->entry)};
    for(unsigned n=0;n<11;n++)if(!separate(w,sizeof(*w),inputs[n],sizes[n])||
        !separate(logical,sizeof(*logical),inputs[n],sizes[n])||!separate(target,sizeof(*target),inputs[n],sizes[n]))return false;
    unsigned destination=ln_n58_wal_data_merge_reserve(d);
    if(destination==UINT32_MAX||!group(v,d->pins,destination,w->physical))return false;
    if(retain&&(!d->merge_full_budget||d->merge_reserve_groups!=d->merge_pin_groups+1u))return false;
    for(unsigned n=0;n<v->logical;n++)w->baseline.owner[n]=0;
    if(legacy){
        if(v->size[4]!=v->logs*3076u||
           (v->logs&&!span(v->section[4],v->size[4])))return false;
        for(unsigned n=0;n<v->logs;n++){
            unsigned l=ln_read_le16(v->section[4]+n*3076u+2u);
            if(l>=v->logical)return false;
            if(w->baseline.owner[l]<255u)w->baseline.owner[l]++;
        }
    }else for(unsigned n=0;n<d->slots;n++)if(d->entry[n].lpn!=UINT32_MAX){
        unsigned l=d->entry[n].lpn/512u;
        if(l>=v->logical)return false;
        if(w->baseline.owner[l]<255u)w->baseline.owner[l]++;
    }
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    unsigned scores=0;
    if(refill&&!v->logs&&d->overlay.units<=LN_N58_WAL_UNITS&&d->slots==d->overlay.units*128u)
        scores=refill_candidates(d,w);
#else
    (void)refill;
#endif
    unsigned chosen=UINT32_MAX,best=0;
    for(unsigned l=0;l<v->logical;l++){
        unsigned priority=w->baseline.owner[l];
        if(!priority)continue;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        for(unsigned i=0;i<scores;i++)if(w->refill[i].logical==l){
            priority+=256u*w->refill[i].pages;
            break;
        }
#endif
        if(priority<=best)continue;
        if(!retain){
            if(!group(v,d->pins,ln_read_le16(v->section[5]+2u*l),w->physical))continue;
            bool protected=false;
            for(unsigned n=0;n<v->logs;n++)if(ln_read_le16(v->section[4]+n*3076u+2u)==l&&
                !group(v,d->pins,ln_read_le16(v->section[4]+n*3076u),w->physical)){protected=true;break;}
            if(!protected){chosen=l;best=priority;}
            continue;
        }
        bool pinned=false,valid=true;unsigned returned=0;
        unsigned base=ln_read_le16(v->section[5]+2u*l);
        if(base>=v->usable||v->work->owner[base]!=2u||
           !retained_group(v,d->pins,base,w->physical,&pinned))continue;
        if(!pinned)returned++;
        else if(!retain)continue;
        for(unsigned n=0;n<v->logs;n++)if(ln_read_le16(v->section[4]+n*3076u+2u)==l){
            unsigned vb=ln_read_le16(v->section[4]+n*3076u);
            if(vb>=v->usable){valid=false;break;}
            if(v->work->owner[vb]!=3u)continue;
            if(!retained_group(v,d->pins,vb,w->physical,&pinned)||(!retain&&pinned)){valid=false;break;}
            if(!pinned)returned++;
        }
        if(valid&&(!retain||d->overlay.units+returned*4u>=12u)){chosen=l;best=priority;}
    }
    if(chosen==UINT32_MAX)return false;
    *logical=chosen;*target=destination;return true;
}
bool ln_n58_wal_merge_choose(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w,unsigned *logical,unsigned *target){
    return choose(d,w,logical,target,false,false,false);
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_merge_refill_choose(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w,
    unsigned *logical,unsigned *target){
    return choose(d,w,logical,target,false,false,true);
}
#endif
bool ln_n58_wal_merge_preserving_pins_choose(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w,unsigned *logical,unsigned *target){
    return choose(d,w,logical,target,true,false,false);
}
bool ln_n58_wal_merge_legacy_choose(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w,unsigned *logical,unsigned *target){
    return choose(d,w,logical,target,false,true,false);
}
bool ln_n58_wal_merge_legacy_preserving_pins_choose(const struct ln_n58_wal_data *d,struct ln_n58_wal_merge_work *w,unsigned *logical,unsigned *target){
    return choose(d,w,logical,target,true,true,false);
}
static unsigned propose(const struct ln_n58_wal_data *d,unsigned logical,unsigned target,
    struct ln_n58_wal_merge_work *w,uint8_t *out,unsigned capacity,bool retain){
    if(!span(d,sizeof(*d))||((uintptr_t)d&3u)||!span(d->base,sizeof(*d->base))||
       !d->complete||d->active||d->error||d->unsafe_latched||!d->epoch||d->epoch==UINT32_MAX||
       !span(d->source,sizeof(*d->source))||d->source->epoch!=d->epoch||d->source->active||
       d->source->unsafe_latched||!d->source->read||!capacity||capacity>LN_N58_WAL_SNAPSHOT_MAX||
       ((uintptr_t)w&3u))return 0;
    const struct ln_n58_wal_baseline *v=d->base;
    if(!span(v->policy,sizeof(*v->policy))||!span(v->work,sizeof(*v->work))||
       !span(v->wire,v->bytes)||!span(d->pins,sizeof(*d->pins))||!span(d->work,sizeof(*d->work))||
       !d->slots||d->slots>LN_N58_WAL_DATA_SLOTS||!span(d->entry,d->slots*sizeof(*d->entry))||
       logical>=v->logical||target>=v->usable||v->work->owner[target]||v->logs>18u||
       !v->free_count||v->free_count>20u||d->overlay.sequence>=UINT32_MAX-1u)return 0;
    const void *inputs[]={d,v,v->wire,v->policy,v->work,d->pins,d->init,d->overlay.wire,
        d->source,d->work,d->entry};
    const unsigned sizes[]={sizeof(*d),sizeof(*v),v->bytes,sizeof(*v->policy),sizeof(*v->work),
        sizeof(*d->pins),4096,d->overlay.bytes,sizeof(*d->source),sizeof(*d->work),d->slots*sizeof(*d->entry)};
    if(!separate(w,sizeof(*w),out,capacity))return 0;
    for(unsigned n=0;n<11;n++)if(!separate(w,sizeof(*w),inputs[n],sizes[n])||
        !separate(out,capacity,inputs[n],sizes[n]))return 0;
    unsigned units=d->overlay.units,overlay_bytes=ln_n58_wal_state_bytes(units);
    if(!overlay_bytes||overlay_bytes>sizeof(w->overlay)||d->slots!=units*128u||
       !ln_n58_wal_data_allocator_state(d,w->overlay,overlay_bytes))return 0;
    if(retain&&(!d->merge_full_budget||d->merge_reserve_groups!=d->merge_pin_groups+1u||
       ln_n58_wal_data_merge_reserve(d)==UINT32_MAX))return 0;
    unsigned old=ln_read_le16(v->section[5]+2u*logical);
    bool pinned;
    if(old==target||old>=v->usable||v->work->owner[old]!=2u||
       !retained_group(v,d->pins,old,w->physical,&pinned)||(!retain&&pinned)||!group(v,d->pins,target,w->physical))return 0;
    unsigned removed=0;
    for(unsigned n=0;n<units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_data_allocator_unit(d,n,&u))return 0;
        if(u.virtual_block==target){
            /* A selected ERASE record alone cannot prove physical emptiness:
             * an interrupted, uncommitted program can have consumed a page. */
            if(u.phase!=LN_N58_WAL_DATA_ERASE||u.append||d->physical_high_water[n]||
               d->high_water[n]||(d->unreadable[n>>5]&(1u<<(n&31u))))return 0;
            removed|=1u<<u.ce;
        }
    }
    if(removed!=15u)return 0;
    unsigned released=1,logs=0;w->released[0]=(uint16_t)old;
    for(unsigned n=0;n<v->logs;n++){
        const uint8_t *log=v->section[4]+n*3076u;
        if(ln_read_le16(log+2)!=logical){logs++;continue;}
        unsigned vb=ln_read_le16(log);
        if(vb<v->usable&&v->work->owner[vb]==3u){
            if(released>=19u||!retained_group(v,d->pins,vb,w->physical,&pinned)||(!retain&&pinned))return 0;
            w->released[released++]=(uint16_t)vb;
        }
    }
    unsigned free_count=0;bool found=false;
    for(unsigned n=0;n<v->free_count;n++){
        unsigned vb=ln_read_le16(v->section[7]+2u*n);
        if(vb==target){found=true;continue;}
        w->free_blocks[free_count++]=(uint16_t)vb;
    }
    if(!found||free_count+released>20u)return 0;
    for(unsigned n=0;n<released;n++)w->free_blocks[free_count++]=w->released[n];
    for(unsigned n=1;n<free_count;n++){
        uint16_t key=w->free_blocks[n];unsigned j=n;
        while(j&&w->free_blocks[j-1u]>key){w->free_blocks[j]=w->free_blocks[j-1u];j--;}
        if(j&&w->free_blocks[j-1u]==key)return 0;w->free_blocks[j]=key;
    }
    unsigned count=0;
    for(unsigned n=0;n<units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_data_allocator_unit(d,n,&u))return 0;
        if(u.virtual_block==target)continue;
        for(unsigned page=0;page<128u;page++)if(u.committed[page>>3]&(1u<<(page&7u))){
            const struct ln_n58_wal_data_entry *entry=d->entry+n*128u+page;
            if(entry->lpn==UINT32_MAX||entry->sequence==UINT32_MAX)return 0;
            if(entry->lpn/512u==logical)u.committed[page>>3]&=(uint8_t)~(1u<<(page&7u));
        }
        w->units[count++]=u;
    }
    if(!retain&&count+released*4u>LN_N58_WAL_UNITS)return 0;
    for(unsigned n=0;n<released;n++){
        if(!retained_group(v,d->pins,w->released[n],w->physical,&pinned)||(!retain&&pinned))return 0;
        /* A free-inventory entry is not an allocator grant. Preserve every
         * original physical R group unchanged, outside all DATA units. */
        if(pinned)continue;
        if(count>LN_N58_WAL_UNITS-4u)return 0;
        for(unsigned ce=0;ce<4;ce++)w->units[count++]=(struct ln_n58_wal_data_unit){
            .block=w->physical[ce],.virtual_block=w->released[n],.ce=(uint8_t)ce,
            .phase=LN_N58_WAL_DATA_ACTIVE,.append=128};
    }
    if(retain&&count<8u)return 0;
    for(unsigned n=1;n<count;n++){
        struct ln_n58_wal_data_unit key=w->units[n];unsigned j=n;
        while(j&&(w->units[j-1u].ce>key.ce||(w->units[j-1u].ce==key.ce&&w->units[j-1u].block>key.block))){
            w->units[j]=w->units[j-1u];j--;
        }
        w->units[j]=key;
    }
    unsigned sizes_out[12],offsets[12],cursor=512;
    for(unsigned n=0;n<12;n++){
        unsigned bytes=n==4?logs*3076u:n==7?free_count*2u:n==8?ln_n58_wal_state_bytes(count):v->size[n];
        sizes_out[n]=bytes;offsets[n]=cursor;
        if(bytes>LN_N58_WAL_SNAPSHOT_MAX-cursor)return 0;cursor=(cursor+bytes+3u)&~3u;
    }
    if(cursor>LN_N58_WAL_SNAPSHOT_MAX-4u||cursor+4u>capacity)return 0;
    unsigned length=cursor+4u;uint32_t sequence=d->overlay.sequence+1u;
    for(unsigned n=0;n<length;n++)out[n]=255;
    for(unsigned n=0;n<512;n++)out[n]=v->wire[n];
    ln_write_le32(out+16,length);ln_write_le32(out+44,logs);ln_write_le32(out+48,free_count);
    ln_write_le32(out+60,sequence);ln_write_le32(out+68,v->flags|LN_N58_WAL_BASELINE_CHANGED);
    for(unsigned n=0;n<12;n++){
        uint8_t *directory=out+320u+16u*n;
        unsigned entries=n==4?logs:n==7?free_count:n==8?count:v->entries[n];
        ln_write_le32(directory+4,offsets[n]);ln_write_le32(directory+8,sizes_out[n]);ln_write_le32(directory+12,entries);
        if(n!=4&&n!=7&&n!=8)for(unsigned j=0;j<v->size[n];j++)out[offsets[n]+j]=v->section[n][j];
    }
    unsigned at=0;
    for(unsigned n=0;n<v->logs;n++)if(ln_read_le16(v->section[4]+n*3076u+2)!=logical){
        for(unsigned j=0;j<3076u;j++)out[offsets[4]+at+j]=v->section[4][n*3076u+j];at+=3076u;
    }
    ln_write_le16(out+offsets[3]+6u*logical,(uint16_t)target);
    ln_write_le32(out+offsets[3]+6u*logical+2,sequence);
    ln_write_le16(out+offsets[5]+2u*logical,(uint16_t)target);
    out[offsets[6]+target]=2;
    for(unsigned n=0;n<released;n++)out[offsets[6]+w->released[n]]=0;
    for(unsigned n=0;n<free_count;n++)ln_write_le16(out+offsets[7]+2u*n,w->free_blocks[n]);
    static const uint8_t domain[8]={'L','N','N','4','B','M','P','1'};
    struct ln_sha256 hash;uint8_t sha[32];ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);
    ln_sha256_update(&hash,out,512);
    for(unsigned n=0;n<12;n++)if(n!=8u&&sizes_out[n])ln_sha256_update(&hash,out+offsets[n],sizes_out[n]);
    ln_sha256_finish(&hash,sha);
    struct ln_n58_wal_state state={.sequence=sequence,.units=count,.unit=w->units};
    for(unsigned n=0;n<32;n++)state.baseline_sha256[n]=sha[n];
    if(!ln_n58_wal_state_encode(v->policy,d->pins,sequence,&state,out+offsets[8],sizes_out[8]))return 0;
    ln_write_le32(out+length-4u,ln_crc32(out,length-4u));
    struct ln_n58_wal_baseline decoded;
    if(!ln_n58_wal_baseline_decode(v->policy,d->init,d->pins,out,length,&w->baseline,&decoded))return 0;
    /* Input hash identities also bind the selected physical DATA inventory. */
    digest(v->wire,v->bytes,sha);if(!equal(sha,d->base_sha256,32))return 0;
    digest(d->overlay.wire,d->overlay.bytes,sha);return equal(sha,d->overlay_sha256,32)?length:0;
}
unsigned ln_n58_wal_merge_propose(const struct ln_n58_wal_data *d,unsigned logical,unsigned target,
    struct ln_n58_wal_merge_work *w,uint8_t *out,unsigned capacity){return propose(d,logical,target,w,out,capacity,false);}
unsigned ln_n58_wal_merge_preserving_pins_propose(const struct ln_n58_wal_data *d,unsigned logical,unsigned target,
    struct ln_n58_wal_merge_work *w,uint8_t *out,unsigned capacity){return propose(d,logical,target,w,out,capacity,true);}
