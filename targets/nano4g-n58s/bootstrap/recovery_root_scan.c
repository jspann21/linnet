#include "recovery_root_scan.h"
#include "recovery_context.h"
#include "recovery_plan_lz4.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b){for(unsigned n=0;n<32;n++)if(a[n]!=b[n])return false;return true;}
static bool identity(const uint8_t *p){
    unsigned zero=0,erased=0;for(unsigned n=0;n<32;n++){zero|=p[n];erased|=p[n]^255u;}return zero&&erased;
}
/* Shared boot tails interleave Root, map and INIT/DRAIN fragments. Recognize
 * only a complete canonical non-Root envelope here, never its authority. Its
 * independent reader still validates the selected Root's exact hash/identity
 * and assembles every fragment. Unknown/torn records remain Root damage. This
 * framing check is self-contained so the SRAM Root selector does not acquire
 * the full context codec or a second allocation. */
static bool other_frame(const uint8_t *f,unsigned member){
    const uint8_t map_magic[8]={'L','N','N','4','R','M','F','1'};
    const uint8_t context_magic[8]={'L','N','N','4','C','T','F','1'};
    const uint8_t plan_magic[8]={'L','N','N','4','D','P','F','1'};
    bool map=true,context=true,plan=true;
    for(unsigned n=0;n<8;n++){
        if(f[n]!=map_magic[n])map=false;
        if(f[n]!=context_magic[n])context=false;
        if(f[n]!=plan_magic[n])plan=false;
    }
    if((!map&&!context&&!plan)||ln_read_le32(f+8)!=1u||ln_read_le32(f+12)!=1536u||
       ln_read_le32(f+16)!=member||!identity(f+32)||!identity(f+64)||!identity(f+96))return false;
    unsigned index=ln_read_le32(f+20),parts=ln_read_le32(f+24),bytes=ln_read_le32(f+28);
    if(map){
        if(bytes<144u||bytes>LN_N58_RECOVERY_MAP_MAX||(bytes-132u)%12u||parts!=(bytes+1403u)/1404u)return false;
    }else if(plan){
        if(bytes<516u||bytes>LN_N58_PLAN_STORED_MAX||parts!=(bytes+1403u)/1404u)return false;
    }else if(bytes!=LN_N58_CONTEXT_BYTES||parts!=LN_N58_CONTEXT_FRAGMENTS)return false;
    if(index>=parts||ln_read_le32(f+1532)!=ln_crc32(f,1532))return false;
    unsigned count=bytes-index*1404u;if(count>1404u)count=1404u;
    for(unsigned n=128u+count;n<1532u;n++)if(f[n]!=255u)return false;
    return true;
}
static bool fail(struct ln_n58_recovery_root_scan *s,unsigned e){s->error=e;s->active=false;return false;}
bool ln_n58_recovery_root_scan_begin(struct ln_n58_recovery_root_scan *s,
    const struct ln_n58_recovery_root *m,uint32_t epoch,uint8_t *scratch){
    if(!separate(s,sizeof(*s),m,sizeof(*m))||!separate(s,sizeof(*s),scratch,4096)||
       !separate(m,sizeof(*m),scratch,4096)||(((uintptr_t)s|(uintptr_t)m)&7u)||
       s->active||s->unsafe_latched||!epoch||epoch==UINT32_MAX||epoch<=s->epoch)return false;
    /* The large seen array is exclusively owned during initialization. The
     * encoder additionally checks it is disjoint from m and scratch. */
    if(!ln_n58_recovery_root_encode(m,(uint8_t *)s->seen,scratch))return false;
    *s=(struct ln_n58_recovery_root_scan){.membership=*m,.epoch=epoch,
        .capacity=128u-(m->state.apple_bytes+1535u)/1536u,.active=true};
    return true;
}
bool ln_n58_recovery_root_scan_page(struct ln_n58_recovery_root_scan *s,uint32_t epoch,
    unsigned member,unsigned ordinal,enum ln_n58_root_page status,const uint8_t *frame,uint8_t *scratch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||member>=3u||ordinal>=s->capacity||
       s->identities>3*126u||s->next!=member*s->capacity+ordinal)return fail(s,LN_N58_ROOT_SCAN_ORDER);
    if(status==LN_N58_ROOT_UNCERTAIN){s->unsafe_latched=true;return fail(s,LN_N58_ROOT_SCAN_UNCERTAIN);}
    if(status<LN_N58_ROOT_RAW_FF||status>LN_N58_ROOT_CORRECTED_FRAME)return fail(s,LN_N58_ROOT_SCAN_ARGUMENT);
    bool decoded=status==LN_N58_ROOT_FRAME||status==LN_N58_ROOT_CORRECTED_FRAME;
    if(decoded&&(!separate(s,sizeof(*s),frame,1536)||!separate(s,sizeof(*s),scratch,4096)||
       !separate(frame,1536,scratch,4096)))return fail(s,LN_N58_ROOT_SCAN_ARGUMENT);
    s->next++;
    if(status==LN_N58_ROOT_RAW_FF)return true;
    s->high_water[member]=ordinal+1u;
    if(status==LN_N58_ROOT_UNREADABLE){s->unreadable_mask|=1u<<member;return true;}
    if(decoded&&other_frame(frame,member))return true;
    struct ln_n58_recovery_root record;
    if(!decoded||!ln_n58_recovery_root_frame_record(frame,member,&record,scratch)){
        s->damaged_mask|=1u<<member;return true;
    }
    if(!ln_n58_recovery_root_same_membership(&s->membership,&record))return fail(s,LN_N58_ROOT_SCAN_FOREIGN);
    const uint8_t *digest=frame+32;bool found=false;
    for(unsigned n=0;n<s->identities;n++)if(s->seen[n].epoch==record.state.generation){
        if(!equal(s->seen[n].digest,digest))return fail(s,LN_N58_ROOT_SCAN_CONFLICT);
        found=true;break;
    }
    if(!found){
        if(s->identities>=3*126u)return fail(s,LN_N58_ROOT_SCAN_ARGUMENT);
        struct ln_n58_root_identity *id=s->seen+s->identities++;id->epoch=record.state.generation;
        for(unsigned n=0;n<32;n++)id->digest[n]=digest[n];
    }
    if(record.state.generation>s->latest.state.generation){
        s->latest=record;s->latest_mask=s->latest_pristine_mask=0;
        for(unsigned n=0;n<3;n++)s->latest_page[n]=0;
        for(unsigned n=0;n<32;n++)s->latest_digest[n]=digest[n];
    }
    if(record.state.generation==s->latest.state.generation){
        unsigned bit=1u<<member;s->latest_mask|=bit;
        if(status==LN_N58_ROOT_FRAME){s->latest_pristine_mask|=bit;s->latest_page[member]=ordinal+1u;}
        else if(!(s->latest_pristine_mask&bit))s->latest_page[member]=ordinal+1u;
    }
    return true;
}
bool ln_n58_recovery_root_scan_finish(struct ln_n58_recovery_root_scan *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!s->active||s->epoch!=epoch)return false;
    if(!s->capacity||s->capacity>126u||s->next!=3u*s->capacity)return fail(s,LN_N58_ROOT_SCAN_ORDER);
    if(s->unreadable_mask)return fail(s,LN_N58_RECOVERY_ROOT_SCAN_UNREADABLE);
    if(!s->latest.state.generation)return fail(s,LN_N58_ROOT_SCAN_EMPTY);
    for(unsigned n=0;n<3;n++){
        if(s->high_water[n]>s->capacity)return fail(s,LN_N58_ROOT_SCAN_ARGUMENT);
        s->free_pages[n]=s->capacity-s->high_water[n];
    }
    s->active=false;s->complete=true;return true;
}
bool ln_n58_recovery_root_scan_closed(const struct ln_n58_recovery_root_scan *s,uint32_t epoch){
    if(!span(s,sizeof(*s))||((uintptr_t)s&7u)||!epoch||epoch==UINT32_MAX||s->epoch!=epoch||
       !s->complete||s->active||s->error||s->unsafe_latched||s->unreadable_mask||
       !s->capacity||s->capacity>126u||s->next!=3u*s->capacity||
       s->latest_mask!=7u||s->latest_pristine_mask!=7u||
       s->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||s->latest.state.flags||
       s->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||!s->latest.state.generation)return false;
    for(unsigned n=0;n<3;n++)if(!s->latest_page[n]||s->latest_page[n]>s->high_water[n]||
        s->high_water[n]>s->capacity||s->free_pages[n]!=s->capacity-s->high_water[n])return false;
    return true;
}
bool ln_n58_recovery_root_scan_map(const struct ln_n58_recovery_root_scan *s,uint32_t epoch,
    struct ln_n58_recovery_policy *p,struct ln_n58_recovery_reference *r){
    if(!separate(s,sizeof(*s),p,sizeof(*p))||!separate(s,sizeof(*s),r,sizeof(*r))||
       !separate(p,sizeof(*p),r,sizeof(*r))||((uintptr_t)s&7u)||
       (((uintptr_t)p|(uintptr_t)r)&3u)||s->epoch!=epoch||!s->complete||s->active||s->error||
       s->unsafe_latched||s->unreadable_mask||!(s->latest.state.flags&LN_N58_JOURNAL_ROOT_OPEN))return false;
    const struct ln_n58_recovery_root *h=&s->latest;
    struct ln_n58_recovery_policy next={.banks=4,.blocks=h->state.physical_blocks,
        .image_bytes=h->recovery_bytes,.wal_abi=h->wal_abi};
    for(unsigned n=0;n<32;n++){
        next.installation_id[n]=h->state.installation_id[n];next.mount_nonce[n]=h->state.mount_nonce[n];
        next.image_sha256[n]=h->recovery_sha256[n];
    }
    if(!ln_n58_recovery_policy_valid(&next)||!ln_n58_recovery_reference_valid(&h->map))return false;
    *p=next;*r=h->map;return true;
}
