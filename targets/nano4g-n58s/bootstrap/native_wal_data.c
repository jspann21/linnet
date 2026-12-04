#include "native_wal_data.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "native_wal_media.h"
#if defined(LINNET_IMAGE_OS)
#include "boot/include/linnet_boot.h"
#include <stddef.h>
#endif
#endif
#include "media_page.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
#include "native_wal_verify.h"
_Static_assert(sizeof(struct ln_n58_wal_data_entry)==8,"Native data index layout changed");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const void *a,const void *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool inputs_separate(const struct ln_n58_wal_data *s,const void *out,unsigned bytes){
    return separate(s,sizeof(*s),out,bytes)&&separate(s->base,sizeof(*s->base),out,bytes)&&
        separate(s->base->wire,s->base->bytes,out,bytes)&&separate(s->base->work,sizeof(*s->base->work),out,bytes)&&
        separate(s->base->policy,sizeof(*s->base->policy),out,bytes)&&separate(s->pins,sizeof(*s->pins),out,bytes)&&
        separate(s->init,4096,out,bytes)&&separate(s->overlay.wire,s->overlay.bytes,out,bytes);
}
static bool fail(struct ln_n58_wal_data *s,unsigned error){
    s->error=error;s->active=s->complete=false;s->source->active=false;return false;
}
static bool current(const struct ln_n58_wal_data *s,uint32_t epoch){
    return span(s,sizeof(*s))&&!((uintptr_t)s&3u)&&s->epoch==epoch&&epoch&&
        !s->unsafe_latched&&s->source->epoch==epoch&&!s->source->unsafe_latched;
}
bool ln_n58_wal_data_begin(struct ln_n58_wal_data *s,const struct ln_n58_wal_baseline *base,
    const struct ln_n58_recovery_pins *pins,const uint8_t *init,const uint8_t *wire,unsigned bytes,
    struct ln_n58_recovery_source *source,uint32_t epoch,struct ln_n58_wal_data_entry *index,unsigned slots,
    struct ln_n58_wal_data_work *work){
    if(!span(s,sizeof(*s))||!span(base,sizeof(*base))||!span(source,sizeof(*source))||
       (((uintptr_t)s|(uintptr_t)base|(uintptr_t)source|(uintptr_t)index)&3u)||((uintptr_t)work&31u)||
       !epoch||epoch==UINT32_MAX||s->active||s->unsafe_latched||epoch<=s->epoch||
       source->epoch!=epoch||source->active||source->unsafe_latched||!source->read||
       !slots||slots>LN_N58_WAL_DATA_SLOTS)return false;
    const void *mut[]={s,source,index,work};
    const unsigned mn[]={sizeof(*s),sizeof(*source),slots*sizeof(*index),sizeof(*work)};
    const void *in[]={base,base->wire,base->policy,base->work,pins,init,wire};
    const unsigned n[]={sizeof(*base),base->bytes,sizeof(*base->policy),sizeof(*base->work),sizeof(*pins),4096,bytes};
    for(unsigned a=0;a<4;a++){
        if(!span(mut[a],mn[a]))return false;
        for(unsigned b=0;b<a;b++)if(!separate(mut[a],mn[a],mut[b],mn[b]))return false;
        for(unsigned b=0;b<7;b++)if(!separate(mut[a],mn[a],in[b],n[b]))return false;
    }
    struct ln_n58_wal_state_view overlay;
    if(!ln_n58_context_validate(&base->policy->context,init,base->policy->init_sha256)||
       !ln_n58_wal_baseline_overlay(base,pins,wire,bytes,&overlay)||slots!=overlay.units*128u)return false;
    uint32_t floor=ln_read_le32(init+56);
    if(!floor||floor==UINT32_MAX||overlay.sequence<floor||overlay.sequence-floor>=0x80000000u)return false;
    struct ln_n58_wal_data next={.base=base,.pins=pins,.init=init,.overlay=overlay,.source=source,
        .entry=index,.work=work,.epoch=epoch,.slots=slots,.minimum=floor,.pin_scan_next=1u,.active=true};
    for(unsigned u=0;u<overlay.units;u++){
        if(!ln_n58_wal_state_unit(&overlay,u,next.unit+u))return false;
        next.high_water[u]=next.unit[u].append;
    }
    digest(base->wire,base->bytes,next.base_sha256);digest(wire,bytes,next.overlay_sha256);
    for(unsigned j=0;j<slots;j++)index[j]=(struct ln_n58_wal_data_entry){UINT32_MAX,UINT32_MAX};
    *s=next;source->active=true;return true;
}
static int read_page(struct ln_n58_wal_data *s,unsigned ce,unsigned row){
    unsigned physical=ln_read_le32(s->base->wire+28);
    enum ln_n58_recovery_read_result result=s->source->read(s->source->context,ce,row,s->work->raw,physical);
    if(s->source->epoch!=s->epoch||!s->source->active||s->source->unsafe_latched){
        s->unsafe_latched=s->source->unsafe_latched=true;return -1;
    }
    if(result==LN_N58_RECOVERY_READ_IDLE)return 1;
    if(result==LN_N58_RECOVERY_READ_FAILED)return 0;
    s->unsafe_latched=s->source->unsafe_latched=true;return -1;
}
static int decode(struct ln_n58_wal_data *s,unsigned ce){
    int bits=ln_n58_media_page_decode(s->work->raw,ln_read_le32(s->base->wire+28),s->base->wire[80+ce],true,s->work->data);
    if(bits>0){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(s->corrected_bits>UINT32_MAX-(unsigned)bits)s->corrected_bits=UINT32_MAX;
        else
#endif
        s->corrected_bits+=(unsigned)bits;
    }
    return bits;
}
/* The retained BASE/work/pins are immutable throughout this exclusive scan.
 * Spread the expensive physical pin lookups over DATA page retirements rather
 * than rescanning every virtual block in the final executive turn. */
static bool retire_page(struct ln_n58_wal_data *s){
    unsigned usable=s->base->usable;
    if(usable<2u||usable>8192u||s->slots<128u||s->slots>LN_N58_WAL_DATA_SLOTS||
       s->next>=s->slots||s->pin_scan_next!=1u+s->next*(usable-1u)/s->slots)return fail(s,7);
    unsigned end=1u+(s->next+1u)*(usable-1u)/s->slots;
    for(unsigned vb=s->pin_scan_next;vb<end;vb++){
        if(s->base->work->owner[vb]!=2u&&s->base->work->owner[vb]!=3u)continue;
        if(ln_n58_wal_baseline_group_pinned(s->base,s->pins,vb))s->pin_scan_groups++;
    }
    s->pin_scan_next=end;s->next++;return true;
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
bool ln_n58_wal_data_retain(struct ln_n58_wal_data *s,uint32_t epoch,
    const struct ln_n58_wal_data_entry *entries,unsigned physical){
    if(!current(s,epoch)||!s->active||!s->source->active||s->next>=s->slots||
       s->slots>LN_N58_WAL_DATA_SLOTS||physical>128u||s->error||!entries||
       s->retained_verified_epoch||s->retained_pages>s->next)return false;
    unsigned unit=s->next/128u,stop=(s->next|7u)+1u;
    if(stop>s->slots)return false;
    s->physical_high_water[unit]=physical;
    if(s->high_water[unit]<physical)s->high_water[unit]=physical;
    while(s->next<stop){
        unsigned page=s->next%128u;
        struct ln_n58_wal_data_entry e=entries[s->next];
        bool committed=ln_n58_wal_state_committed(&s->overlay,unit,page);
        if(committed){
            uint32_t first=s->base->policy->context.media_first_page;
            if(e.lpn<first||e.lpn-first>=s->base->policy->context.media_pages||page>=physical||
               e.sequence<=s->minimum||e.sequence>s->overlay.sequence||e.sequence==UINT32_MAX)return false;
            s->committed++;
        }else if(e.sequence!=UINT32_MAX||e.lpn!=UINT32_MAX)return false;
        s->entry[s->next]=e;
        if(!retire_page(s))return false;
        s->retained_pages++;
    }
    return true;
}
#endif
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Foreground reads may check either a physical DATA unit or a baseline
 * page outside that inventory. Preserve that distinction across HEAD updates. */
static uint32_t read_correction_check(const struct ln_n58_wal_data *s){
    return ln_crc32_update((uint32_t)(uintptr_t)s->entry^s->slots,
        (const uint8_t *)&s->read_corrections,5u*sizeof(uint32_t));
}
static bool read_corrections_current(const struct ln_n58_wal_data *s){
    if(!s->read_corrections.bits)return !s->read_corrections.base_bits&&!s->read_corrections.check&&
        !(s->read_corrections.units[0]|s->read_corrections.units[1]|s->read_corrections.units[2]);
    return s->read_corrections.base_bits<=s->read_corrections.bits&&s->read_corrections.check==read_correction_check(s);
}
bool ln_n58_wal_data_weak_units(const struct ln_n58_wal_data *s,uint32_t weak[3]){
    if(!s->overlay.units||s->overlay.units>80u||s->corrected_bits==UINT32_MAX||
       s->census_corrected_bits>s->corrected_bits||s->corrected_bits-s->census_corrected_bits!=s->read_corrections.bits||
       !read_corrections_current(s))return false;
    unsigned census=0,reads=0;
    for(unsigned n=0;n<96u;n++){
        unsigned word=n/32u;uint32_t bit=1u<<(n%32u);
        if(n>=s->overlay.units&&((s->corrected_units[word]|s->read_corrections.units[word])&bit))return false;
        census+=(s->corrected_units[word]&bit)!=0;reads+=(s->read_corrections.units[word]&bit)!=0;
    }
    unsigned native=s->read_corrections.bits-s->read_corrections.base_bits;
    if((!census)!=(!s->census_corrected_bits)||census>s->census_corrected_bits||(!reads)!=(!native)||reads>native)return false;
    for(unsigned i=0;i<3u;i++)weak[i]=s->corrected_units[i]|s->read_corrections.units[i];
    return true;
}
bool ln_n58_wal_data_recheck_page(struct ln_n58_wal_data *s,uint32_t epoch,unsigned slot){
    if(!current(s,epoch)||!s->complete||s->active||s->error||s->source->active||
       !s->overlay.units||s->overlay.units>80u||s->slots!=s->overlay.units*128u||slot>=s->slots)return false;
    unsigned n=slot/128u,page=slot%128u,high=s->physical_high_water[n],physical=ln_read_le32(s->base->wire+28);
    struct ln_n58_wal_data_unit unit;
    if(high>128u||(physical!=4224u&&physical!=4314u)||!ln_n58_wal_state_unit(&s->overlay,n,&unit)||
       unit.ce>=4u||!equal(&unit,s->unit+n,sizeof(unit)))return false;
    s->source->active=true;int status=read_page(s,unit.ce,(uint32_t)unit.block*128u+page);
    if(!s->unsafe_latched)s->source->active=false;
    if(status!=1)return false;
    bool blank=ln_n58_wal_media_erased(s->work->raw,physical);
    bool member=(unit.committed[page/8u]&(1u<<(page%8u)))!=0;
    const struct ln_n58_wal_data_entry *e=s->entry+slot;
    if((page>=high&&!blank)||(page+1u==high&&blank)||member!=(e->lpn!=UINT32_MAX))return false;
    if(!member)return true;
    uint8_t *raw=s->work->raw;
    return !blank&&ln_n58_media_page_decode(raw,physical,s->base->wire[80u+unit.ce],true,s->work->data)>=0&&
        ln_read_le32(raw)==e->lpn&&ln_read_le32(raw+4)==e->sequence&&raw[8]==255u&&raw[9]==LN_N58_WAL_DATA_TYPE;
}
static uint32_t range_seed(const struct ln_n58_wal_data *s){
    return ~(s->epoch^(uint32_t)(uintptr_t)s->entry);
}
static void complete_sequence_range(struct ln_n58_wal_data *s,unsigned unit){
    unsigned first=unit*128u;uint32_t minimum=UINT32_MAX,maximum=0;
    for(unsigned n=0;n<128u;n++){
        uint32_t value=s->entry[first+n].sequence;
        if(value==UINT32_MAX)continue;
        if(value<minimum)minimum=value;
        if(value>maximum)maximum=value;
    }
    struct ln_n58_wal_data_work *w=s->work;
    w->sequence_range[unit].minimum=minimum;w->sequence_range[unit].maximum=maximum;
    w->range_crc=ln_crc32_update(w->range_crc,(const uint8_t *)&w->sequence_range[unit],
        sizeof(w->sequence_range[unit]));
}
static bool duplicate_pair(const struct ln_n58_wal_data *s,unsigned slot,uint32_t lpn,uint32_t sequence){
    const struct ln_n58_wal_data_work *w=s->work;
    unsigned units=slot/128u,first=0;
    if(units&&units<80u&&!s->retained_pages&&
       w->range_crc==ln_crc32_update(range_seed(s),(const uint8_t *)w->sequence_range,
           units*sizeof(w->sequence_range[0]))){
        for(unsigned unit=0;unit<units;unit++){
            if(sequence>=w->sequence_range[unit].minimum&&sequence<=w->sequence_range[unit].maximum){
                for(unsigned n=first;n<first+128u;n++)
                    if(s->entry[n].lpn==lpn&&s->entry[n].sequence==sequence)return true;
            }
            first+=128u;
        }
    }
    /* The current unit is still growing. A retained scan or damaged range
     * scratch compares every preceding slot using the original predicate. */
    for(unsigned n=first;n<slot;n++)
        if(s->entry[n].lpn==lpn&&s->entry[n].sequence==sequence)return true;
    return false;
}
#endif
bool ln_n58_wal_data_step(struct ln_n58_wal_data *s,uint32_t epoch){
    if(!current(s,epoch)||!s->active||!s->source->active||s->next>=s->slots)return false;
    unsigned i=s->next,unit=i/128u,page=i%128u;const struct ln_n58_wal_data_unit *u=s->unit+unit;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(!page&&!s->retained_pages&&unit<80u){
        if(!unit)s->work->range_crc=range_seed(s);
        else complete_sequence_range(s,unit-1u);
    }
#endif
    bool committed=ln_n58_wal_state_committed(&s->overlay,unit,page);
    int status=read_page(s,u->ce,(uint32_t)u->block*128u+page);
    if(status<0)return fail(s,1);
    if(!status){
        s->unreadable[unit>>5]|=1u<<(unit&31u);
        if(committed)return fail(s,2);
        s->high_water[unit]=s->physical_high_water[unit]=128;return retire_page(s);
    }
    unsigned physical=ln_read_le32(s->base->wire+28);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    bool blank=ln_n58_wal_media_erased(s->work->raw,physical);
#else
    bool blank=true;
    for(unsigned n=0;n<physical;n++)if(s->work->raw[n]!=255u){blank=false;break;}
#endif
    if(!blank){
        if(s->high_water[unit]<page+1u)s->high_water[unit]=page+1u;
        s->physical_high_water[unit]=page+1u;
    }
    if(committed){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        int bits=blank?-1:decode(s,u->ce);
        if(bits<0)return fail(s,3);
        if(bits){
            s->corrected_units[unit/32u]|=1u<<(unit%32u);
            s->census_corrected_bits+=(unsigned)bits;
        }
#else
        if(blank||decode(s,u->ce)<0)return fail(s,3);
#endif
        uint32_t lpn=ln_read_le32(s->work->raw),usn=ln_read_le32(s->work->raw+4);
        uint32_t first=s->base->policy->context.media_first_page,pages=s->base->policy->context.media_pages;
        if(s->work->raw[8]!=255u||s->work->raw[9]!=LN_N58_WAL_DATA_TYPE||lpn<first||lpn-first>=pages||
           usn<=s->minimum||usn>s->overlay.sequence||usn==UINT32_MAX)return fail(s,4);
        if(ln_n58_wal_baseline_matches_sequence(s->base,lpn,usn))return fail(s,5);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        if(duplicate_pair(s,i,lpn,usn))return fail(s,5);
#else
        for(unsigned j=0;j<i;j++)if(s->entry[j].lpn==lpn&&s->entry[j].sequence==usn)return fail(s,5);
#endif
        s->entry[i]=(struct ln_n58_wal_data_entry){lpn,usn};s->committed++;
    }
    return retire_page(s);
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Same canonical field order as the streaming digest below. Keep the
 * changing allocator index separate from the fixed-size header on stack. */
struct ln_n58_inventory_header {
    uint32_t bounds[8];
    uint8_t base[32],overlay[32];
    uint32_t physical[80],logical[80],unreadable[3],corrected,corrected_units[3];
};
_Static_assert(sizeof(struct ln_n58_inventory_header)==764,"inventory prefix wire size");
static bool index_digest(const struct ln_n58_wal_data *s,const uint8_t *expected,uint8_t *result){
    if(!s->entry||!s->slots||s->slots>LN_N58_WAL_DATA_SLOTS)return false;
    struct ln_n58_inventory_header h={.bounds={s->slots,s->minimum,s->committed,s->merge_pin_groups,
        s->merge_reserve_groups,s->merge_full_budget,s->pin_scan_next,s->pin_scan_groups},
        .corrected=s->census_corrected_bits};
    __builtin_memcpy(h.base,s->base_sha256,sizeof(h.base));
    __builtin_memcpy(h.overlay,s->overlay_sha256,sizeof(h.overlay));
    __builtin_memcpy(h.physical,s->physical_high_water,sizeof(h.physical));
    __builtin_memcpy(h.logical,s->high_water,sizeof(h.logical));
    __builtin_memcpy(h.unreadable,s->unreadable,sizeof(h.unreadable));
    __builtin_memcpy(h.corrected_units,s->corrected_units,sizeof(h.corrected_units));
    return ln_n58_wal_index_digest(&h,sizeof(h),s->entry,s->slots*sizeof(*s->entry),expected,result);
}
#endif
bool ln_n58_wal_data_inventory_current(const struct ln_n58_wal_data *s){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    return index_digest(s,s->inventory_sha256,0);
#else
    uint8_t sha[32];ln_n58_wal_data_inventory_digest(s,sha);return equal(sha,s->inventory_sha256,32);
#endif
}
void ln_n58_wal_data_inventory_digest(const struct ln_n58_wal_data *s,uint8_t sha[32]){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(!index_digest(s,0,sha))__builtin_memset(sha,0,32);
#else
    struct ln_sha256 hash;ln_sha256_init(&hash);
    const uint32_t bounds[]={s->slots,s->minimum,s->committed,s->merge_pin_groups,s->merge_reserve_groups,
        s->merge_full_budget,s->pin_scan_next,s->pin_scan_groups};
    ln_sha256_update(&hash,(const uint8_t *)bounds,sizeof(bounds));
    ln_sha256_update(&hash,s->base_sha256,32);ln_sha256_update(&hash,s->overlay_sha256,32);
    ln_sha256_update(&hash,(const uint8_t *)s->physical_high_water,sizeof(s->physical_high_water));
    ln_sha256_update(&hash,(const uint8_t *)s->high_water,sizeof(s->high_water));
    ln_sha256_update(&hash,(const uint8_t *)s->unreadable,sizeof(s->unreadable));
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    ln_sha256_update(&hash,(const uint8_t *)&s->census_corrected_bits,sizeof(s->census_corrected_bits));
    ln_sha256_update(&hash,(const uint8_t *)s->corrected_units,sizeof(s->corrected_units));
#endif
    ln_sha256_update(&hash,(const uint8_t *)s->entry,s->slots*sizeof(*s->entry));
    ln_sha256_finish(&hash,sha);
#endif
}
bool ln_n58_wal_data_finish(struct ln_n58_wal_data *s,uint32_t epoch){
    if(!current(s,epoch)||!s->active||!s->source->active||s->next!=s->slots)return false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    /* An imported prefix cannot become an ordinary physical census if the
     * outer continuation state is lost. Only its final comparison seals it. */
    if(s->retained_pages>s->slots||(s->retained_pages?s->retained_verified_epoch!=epoch:s->retained_verified_epoch!=0u))
        return fail(s,7);
#endif
    uint8_t sha[32];digest(s->base->wire,s->base->bytes,sha);
    if(!equal(sha,s->base_sha256,32))return fail(s,6);
    digest(s->overlay.wire,s->overlay.bytes,sha);
    if(!equal(sha,s->overlay_sha256,32)||!ln_n58_context_validate(&s->base->policy->context,s->init,s->base->policy->init_sha256))return fail(s,6);
    if(s->pin_scan_next!=s->base->usable)return fail(s,7);
    unsigned pinned=s->pin_scan_groups,live=0;
    for(unsigned n=0;n<s->overlay.units;n++)if(s->unit[n].phase!=LN_N58_WAL_DATA_RETIRED)live++;
    s->merge_pin_groups=pinned;
    s->merge_full_budget=live/4u>=pinned+2u;
    s->merge_reserve_groups=s->merge_full_budget?pinned+1u:1u;
    ln_n58_wal_data_inventory_digest(s,s->inventory_sha256);
    s->active=false;s->complete=true;s->source->active=false;return true;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* A missing legacy lookup can also mean invalid geometry or a rejected VFL
 * mapping. Only the canonical never-observed reservation has disk bytes
 * defined by an erased physical page (as in native closed-group copy). */
static bool blank_reservation(struct ln_n58_wal_data *s,uint32_t lpn,unsigned *ce,uint32_t *row){
    const struct ln_n58_wal_baseline *v=s->base;
    unsigned logical=lpn/512u,page=lpn%512u;
    if(s->error||!s->complete||s->active||v->bytes<516u||v->bytes>LN_N58_WAL_SNAPSHOT_MAX||v->usable>8192u||
       v->usable<=23u||v->logical!=v->usable-23u||logical>=v->logical||v->logs>18u||
       v->usable!=ln_read_le32(v->wire+32)||v->logical!=ln_read_le32(v->wire+40)||
       v->logs!=ln_read_le32(v->wire+44)||s->overlay.units>80u||!s->overlay.units||
       s->slots!=s->overlay.units*128u||s->next!=s->slots||
       s->overlay.bytes!=ln_n58_wal_state_bytes(s->overlay.units))return false;
    uint8_t sha[32];
    digest(v->wire,v->bytes,sha);if(!equal(sha,s->base_sha256,32))return false;
    digest(s->overlay.wire,s->overlay.bytes,sha);if(!equal(sha,s->overlay_sha256,32))return false;
    ln_n58_wal_data_inventory_digest(s,sha);if(!equal(sha,s->inventory_sha256,32))return false;
    const unsigned fields[]={1u,3u,4u,5u};
    const unsigned sizes[]={4u*4112u,6u*v->logical,3076u*v->logs,2u*v->logical};
    for(unsigned n=0;n<4u;n++){
        unsigned i=fields[n],offset=ln_read_le32(v->wire+324u+16u*i);
        if(offset>v->bytes-4u||sizes[n]>v->bytes-4u-offset||
           ln_read_le32(v->wire+328u+16u*i)!=sizes[n]||v->section[i]!=v->wire+offset)return false;
    }
    if(ln_read_le16(v->section[3]+6u*logical)!=UINT16_MAX||
       ln_read_le32(v->section[3]+6u*logical+2u))return false;
    for(unsigned n=0;n<v->logs;n++){
        const uint8_t *log=v->section[4]+3076u*n;
        if(ln_read_le16(log+2)==logical&&ln_read_le16(log+4u+2u*page)!=UINT16_MAX)return false;
    }
    unsigned vb=ln_read_le16(v->section[5]+2u*logical);
    uint16_t block;
    *ce=page&3u;
    if(vb>=v->usable||v->work->owner[vb]!=2u||
       !ln_n58_wal_baseline_physical(v,*ce,vb,&block))return false;
    *row=(uint32_t)block*128u+page/4u;
    if(ln_n58_recovery_pins_protected(s->pins,*ce,*row))return false;
    for(unsigned n=0;n<s->overlay.units;n++){
        struct ln_n58_wal_data_unit u;
        if(!ln_n58_wal_state_unit(&s->overlay,n,&u)||(u.ce==*ce&&u.block==block))return false;
    }
    return true;
}
static bool read_blank_reservation(struct ln_n58_wal_data *s,uint32_t epoch,uint32_t lpn,uint8_t *out,unsigned bytes){
    const struct ln_n58_wal_baseline *v=s->base;
    struct ln_n58_recovery_source *source=s->source;
    struct ln_n58_wal_data_work *work=s->work;
    const struct ln_n58_recovery_pins *pins=s->pins;
    const struct ln_n58_wal_data_entry *entry=s->entry;
    const void *cookie=source->context;
    unsigned ce,checked_ce,physical=ln_read_le32(v->wire+28);
    uint32_t row,checked_row;
    uint8_t inventory[32],pin_sha[32],checked_pin_sha[32];
    if((physical!=4224u&&physical!=4314u)||!blank_reservation(s,lpn,&ce,&row))return false;
    for(unsigned n=0;n<32;n++)inventory[n]=s->inventory_sha256[n];
    digest((const uint8_t *)pins,sizeof(*pins),pin_sha);
    source->active=true;
    int status=read_page(s,ce,row);
    if(s->source!=source){s->error=1;s->complete=false;s->unsafe_latched=source->unsafe_latched=true;source->active=false;return false;}
    if(status<0||!current(s,epoch)){s->source->unsafe_latched=s->unsafe_latched=true;return fail(s,1);}
    if(!status)return fail(s,2);
    if(s->base!=v||s->work!=work||s->pins!=pins||s->entry!=entry||source->context!=cookie||
       physical!=ln_read_le32(v->wire+28)||!equal(inventory,s->inventory_sha256,32)||
       !blank_reservation(s,lpn,&checked_ce,&checked_row)||ce!=checked_ce||row!=checked_row)return fail(s,6);
    digest((const uint8_t *)pins,sizeof(*pins),checked_pin_sha);
    if(!equal(checked_pin_sha,pin_sha,32))return fail(s,6);
    if(!ln_n58_wal_media_erased(work->raw,physical))return fail(s,3);
    for(unsigned n=0;n<bytes;n++)out[n]=0;
    s->source->active=false;return true;
}

_Static_assert(LN_N58_WAL_DATA_SLOTS<UINT16_MAX,"A read slot needs a distinct absent value");

static uint32_t read_run_crc(const struct ln_n58_wal_read_run *run){
    return ln_crc32((const uint8_t *)run,offsetof(struct ln_n58_wal_read_run,crc));
}

/* The admitted index is immutable while a read is in flight. Store only slot
 * hints; resolve the BASE and physical address afresh for each page. Protect
 * absent hints as well as hits: an older BASE page can have valid BCH. */
static unsigned read_run_slot(struct ln_n58_wal_data *s,uint32_t first,unsigned pages,unsigned offset){
    struct ln_n58_wal_read_run *run=&s->work->read_run;
    if(!offset||run->pages!=pages||run->first_lpn!=first||run->epoch!=s->epoch||
       run->overlay_sequence!=s->overlay.sequence||run->index!=s->entry||run->index_slots!=s->slots||
       !equal(run->inventory,s->inventory_sha256,32)||run->crc!=read_run_crc(run)){
        run->index=s->entry;run->index_slots=s->slots;run->epoch=s->epoch;
        run->overlay_sequence=s->overlay.sequence;run->first_lpn=first;run->pages=pages;
        __builtin_memcpy(run->inventory,s->inventory_sha256,sizeof(run->inventory));
        __builtin_memset(run->slot_plus_one,0,sizeof(run->slot_plus_one));
        __builtin_memset(run->sequence,0,sizeof(run->sequence));
        for(unsigned i=0;i<s->slots;i++){
            unsigned page=s->entry[i].lpn-first;
            if(page<pages&&(!run->slot_plus_one[page]||s->entry[i].sequence>run->sequence[page])){
                run->slot_plus_one[page]=(uint16_t)(i+1u);
                run->sequence[page]=s->entry[i].sequence;
            }
        }
        run->crc=read_run_crc(run);
    }
    return (unsigned)run->slot_plus_one[offset]-1u; /* Zero encodes a missing native slot. */
}
#endif
static bool read_payload(struct ln_n58_wal_data *s,uint32_t epoch,uint64_t sector,uint8_t *out,unsigned bytes,
                         uint32_t first_page,unsigned run_pages){
    if(!current(s,epoch)||!s->complete||s->active||s->source->active||
       (bytes!=512u&&bytes!=4096u)||(bytes==4096u&&(sector&7u))||
       sector>=(uint64_t)s->base->policy->context.media_pages*8u||!inputs_separate(s,out,bytes)||
       !separate(s->source,sizeof(*s->source),out,bytes)||!separate(s->work,sizeof(*s->work),out,bytes)||
       !separate(s->entry,s->slots*sizeof(*s->entry),out,bytes))return false;
    uint32_t lpn=s->base->policy->context.media_first_page+(uint32_t)(sector/8u);
    struct ln_n58_wal_baseline_source old;bool have=ln_n58_wal_baseline_lookup(s->base,lpn,&old),native=false;
    uint32_t sequence=have?old.sequence:0,row=have?old.row:0;unsigned ce=have?old.ce:0;
    unsigned begin=0,end=s->slots;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(run_pages){
        uint32_t media_pages=s->base->policy->context.media_pages;
        uint32_t offset=(uint32_t)(sector/8u)-first_page;
        if(run_pages>LN_N58_WAL_RUN_PAGES||first_page>=media_pages||run_pages>media_pages-first_page||
           offset>=run_pages||s->slots>LN_N58_WAL_DATA_SLOTS)return false;
        unsigned slot=read_run_slot(s,lpn-offset,run_pages,offset);
        if(slot==UINT32_MAX)end=0;
        else if(slot<s->slots&&s->entry[slot].lpn==lpn&&s->entry[slot].sequence==s->work->read_run.sequence[offset]){
            begin=slot;end=slot+1u;
        }else s->work->read_run.pages=0; /* Use the full scan for an inconsistent hint. */
    }
#else
    (void)first_page;(void)run_pages;
#endif
    for(unsigned i=begin;i<end;i++)if(s->entry[i].lpn==lpn&&(!have||s->entry[i].sequence>sequence)){
        const struct ln_n58_wal_data_unit *u=s->unit+i/128u;
        sequence=s->entry[i].sequence;ce=u->ce;row=(uint32_t)u->block*128u+i%128u;have=native=true;
    }
    if(!have){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
        return read_blank_reservation(s,epoch,lpn,out,bytes);
#else
        return false;
#endif
    }
    s->source->active=true;int status=read_page(s,ce,row);
    if(status<0)return fail(s,1);
    if(!status)return fail(s,2);
    int bits=decode(s,ce);if(bits<0)return fail(s,3);
    const uint8_t *raw=s->work->raw;
    uint32_t actual=ln_read_le32(raw+4);
    bool sequence_ok=actual==sequence||(!native&&old.closed&&old.page<511u&&actual<sequence&&
        s->base->sequence-actual<0x80000000u);
    if(ln_read_le32(raw)!=lpn||!sequence_ok||raw[8]!=255u||
       (native?raw[9]!=LN_N58_WAL_DATA_TYPE:(raw[9]!=0x40u&&raw[9]!=0x41u)))return fail(s,4);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    if(bits>0&&s->corrected_bits!=UINT32_MAX&&read_corrections_current(s)&&
       s->census_corrected_bits<=s->corrected_bits-(unsigned)bits&&
       s->read_corrections.bits==s->corrected_bits-(unsigned)bits-s->census_corrected_bits){
        unsigned unit=0;
        if(native)while(unit<s->overlay.units&&(s->unit[unit].ce!=ce||s->unit[unit].block!=row/128u))unit++;
        if(!native||(unit<s->overlay.units&&unit<80u)){
            if(native)s->read_corrections.units[unit/32u]|=1u<<(unit%32u);
            else s->read_corrections.base_bits+=(unsigned)bits;
            s->read_corrections.bits+=(unsigned)bits;
            s->read_corrections.check=read_correction_check(s);
        }
    }
#endif
    unsigned offset=(unsigned)(sector&7u)*512u;
    __builtin_memcpy(out,s->work->data+offset,bytes);
    s->source->active=false;return true;
}
bool ln_n58_wal_data_read512(struct ln_n58_wal_data *s,uint32_t epoch,uint64_t sector,uint8_t *out){
    return read_payload(s,epoch,sector,out,512,0,0);
}
bool ln_n58_wal_data_read4096(struct ln_n58_wal_data *s,uint32_t epoch,uint32_t page,uint8_t *out){
    return read_payload(s,epoch,(uint64_t)page*8u,out,4096,0,0);
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_wal_data_read_run4096(struct ln_n58_wal_data *s,uint32_t epoch,
                                  uint32_t first_page,unsigned pages,uint32_t page,uint8_t *out){
    return pages>=2u&&read_payload(s,epoch,(uint64_t)page*8u,out,4096,first_page,pages);
}
#endif
bool ln_n58_wal_data_allocator_unit(const struct ln_n58_wal_data *s,unsigned index,struct ln_n58_wal_data_unit *out){
    if(!span(s,sizeof(*s))||!current(s,s->epoch)||!s->complete||s->active||s->error||
       s->next!=s->slots||!s->overlay.units||s->overlay.units>80u||s->slots!=s->overlay.units*128u||index>=s->overlay.units||
       ((uintptr_t)out&3u)||!inputs_separate(s,out,sizeof(*out))||
       !separate(s->entry,s->slots*sizeof(*s->entry),out,sizeof(*out))||
       !separate(s->work,sizeof(*s->work),out,sizeof(*out))||!separate(s->source,sizeof(*s->source),out,sizeof(*out)))return false;
    struct ln_n58_wal_data_unit unit;
    if(!ln_n58_wal_state_unit(&s->overlay,index,&unit)||!equal(&unit,s->unit+index,sizeof(unit)))return false;
    bool empty=true;for(unsigned n=0;n<16;n++)if(unit.committed[n])empty=false;
    if(empty&&!s->physical_high_water[index]&&!(s->unreadable[index>>5]&(1u<<(index&31u)))){
        unit.phase=LN_N58_WAL_DATA_ERASE;unit.append=0;
    }
    *out=unit;return true;
}
bool ln_n58_wal_data_allocator_state(const struct ln_n58_wal_data *s,uint8_t *out,unsigned bytes){
    if(!span(s,sizeof(*s))||!bytes||bytes>2052u||!inputs_separate(s,out,bytes)||bytes!=ln_n58_wal_state_bytes(s->overlay.units)||
       !separate(s->entry,s->slots*sizeof(*s->entry),out,bytes)||!separate(s->work,sizeof(*s->work),out,bytes)||
       !separate(s->source,sizeof(*s->source),out,bytes))return false;
    struct ln_n58_wal_data_unit units[80];
    for(unsigned n=0;n<s->overlay.units;n++)if(!ln_n58_wal_data_allocator_unit(s,n,units+n))return false;
    struct ln_n58_wal_state state={.sequence=s->overlay.sequence,.units=s->overlay.units,.unit=units};
    for(unsigned n=0;n<32;n++)state.baseline_sha256[n]=s->overlay.wire[32+n];
    return ln_n58_wal_state_encode(s->base->policy,s->pins,s->base->sequence,&state,out,bytes);
}
bool ln_n58_wal_data_merge_reserves(const struct ln_n58_wal_data *s,uint32_t excluded[3],unsigned *first){
    if(!span(s,sizeof(*s))||!current(s,s->epoch)||!s->complete||s->active||s->error||
       !s->overlay.units||s->overlay.units>80u||s->source->active||
       (((uintptr_t)excluded|(uintptr_t)first)&3u)||!inputs_separate(s,excluded,12)||!inputs_separate(s,first,4)||
       !separate(excluded,12,first,4)||
       !separate(excluded,12,s->source,sizeof(*s->source))||!separate(first,4,s->source,sizeof(*s->source))||
       !separate(excluded,12,s->work,sizeof(*s->work))||!separate(first,4,s->work,sizeof(*s->work))||
       !separate(excluded,12,s->entry,s->slots*sizeof(*s->entry))||
       !separate(first,4,s->entry,s->slots*sizeof(*s->entry)))return false;
    uint32_t mask[3]={0};unsigned selected=UINT32_MAX,count=0;
    unsigned required=s->merge_reserve_groups?s->merge_reserve_groups:1u;
    if(required>20u)return false;
    if(s->overlay.units<8u){for(unsigned n=0;n<3;n++)excluded[n]=0;*first=UINT32_MAX;return true;}
    for(unsigned n=0;n<s->overlay.units;n++){
        if(s->unit[n].ce)continue;
        unsigned vb=s->unit[n].virtual_block,members=0;
        if(vb==UINT16_MAX)continue;
        for(unsigned j=0;j<s->overlay.units;j++)if(s->unit[j].virtual_block==vb){
            struct ln_n58_wal_data_unit u;
            if(!ln_n58_wal_data_allocator_unit(s,j,&u))return false;
            if(u.phase==LN_N58_WAL_DATA_ERASE&&!u.append&&!s->physical_high_water[j]&&
               !s->high_water[j]&&!(s->unreadable[j>>5]&(1u<<(j&31u))))members|=1u<<u.ce;
        }
        if(members==15u){
            if(selected==UINT32_MAX)selected=vb;
            for(unsigned j=0;j<s->overlay.units;j++)if(s->unit[j].virtual_block==vb)mask[j>>5]|=1u<<(j&31u);
            if(++count==required)break;
        }
    }
    if(count<required)return false;
    for(unsigned n=0;n<3;n++)excluded[n]=mask[n];*first=selected;return true;
}
unsigned ln_n58_wal_data_merge_reserve(const struct ln_n58_wal_data *s){
    uint32_t excluded[3];unsigned first;
    return ln_n58_wal_data_merge_reserves(s,excluded,&first)?first:UINT32_MAX;
}
bool ln_n58_wal_data_merge_needs_fold_recovery(const struct ln_n58_wal_data *s){
    if(!span(s,sizeof(*s))||!current(s,s->epoch)||!s->complete||s->active||s->error||
       s->source->active||s->overlay.units<8u||s->overlay.units>80u)return false;
    unsigned required=s->merge_reserve_groups?s->merge_reserve_groups:1u;
    if(required>20u)return false;
    unsigned normalized=0,current_groups=0;
    for(unsigned n=0;n<s->overlay.units;n++){
        if(s->unit[n].ce)continue;
        unsigned vb=s->unit[n].virtual_block,members=0,ready=0;
        if(vb==UINT16_MAX)continue;
        for(unsigned j=0;j<s->overlay.units;j++)if(s->unit[j].virtual_block==vb){
            struct ln_n58_wal_data_unit u;
            if(!ln_n58_wal_data_allocator_unit(s,j,&u))return false;
            if(u.phase==LN_N58_WAL_DATA_ERASE&&!u.append&&!s->physical_high_water[j]&&
               !(s->unreadable[j>>5]&(1u<<(j&31u)))){
                members|=1u<<u.ce;
                if(!s->high_water[j])ready|=1u<<u.ce;
            }
        }
        if(members==15u)normalized++;
        if(ready==15u)current_groups++;
    }
    return normalized>=required&&current_groups<required;
}
