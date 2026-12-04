#include "journal_scan.h"
static bool disjoint(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
bool ln_n58_root_scan_begin(struct ln_n58_root_scan *s,const struct ln_n58_journal_root *m){
    if(!disjoint(s,sizeof(*s),m,sizeof(*m))||((uintptr_t)s&7u)||((uintptr_t)m&7u))return false;
    *s=(struct ln_n58_root_scan){0};
    /* Encoding checks all invariants without adding a public valid-record API.
     * This temporary header uses workspace that is subsequently initialized. */
    if(!ln_n58_journal_root_encode(m,(uint8_t *)s->seen)){
        s->error=LN_N58_ROOT_SCAN_ARGUMENT;return false;
    }
    for(unsigned n=0;n<3*126;n++)s->seen[n]=(struct ln_n58_root_identity){0};
    s->membership=*m;s->capacity=128u-(m->apple_bytes+1535u)/1536u;return true;
}
bool ln_n58_root_scan_page(struct ln_n58_root_scan *s,unsigned member,unsigned ordinal,
    enum ln_n58_root_page status,const uint8_t *frame,uint8_t *scratch){
    if(!s||((uintptr_t)s&7u)||(uintptr_t)s>UINTPTR_MAX-sizeof(*s)||s->error||s->complete)return false;
    if(!s->capacity||s->capacity>126u||member>=3u||ordinal>=s->capacity||
       s->identities>3*126u||s->next!=member*s->capacity+ordinal){s->error=LN_N58_ROOT_SCAN_ORDER;return false;}
    if(status<LN_N58_ROOT_RAW_FF||status>LN_N58_ROOT_CORRECTED_FRAME){s->error=LN_N58_ROOT_SCAN_ARGUMENT;return false;}
    if(status==LN_N58_ROOT_UNCERTAIN){s->error=LN_N58_ROOT_SCAN_UNCERTAIN;return false;}
    if((status==LN_N58_ROOT_FRAME||status==LN_N58_ROOT_CORRECTED_FRAME)&&(!disjoint(s,sizeof(*s),scratch,4096)||
       !disjoint(s,sizeof(*s),frame,1536)||!disjoint(frame,1536,scratch,4096))){
        s->error=LN_N58_ROOT_SCAN_ARGUMENT;return false;
    }
    s->next++;
    if(status==LN_N58_ROOT_RAW_FF)return true;
    s->high_water[member]=ordinal+1u;
    if(status==LN_N58_ROOT_UNREADABLE){s->unreadable_mask|=1u<<member;return true;}
    if(status==LN_N58_ROOT_DAMAGED||!ln_n58_journal_frame_decode(frame,member,scratch)){
        s->damaged_mask|=1u<<member;return true;
    }
    struct ln_n58_journal_root record;
    if(!ln_n58_journal_root_decode(scratch,&record)){s->error=LN_N58_ROOT_SCAN_ARGUMENT;return false;}
    if(!ln_n58_journal_root_same_membership(&s->membership,&record)){s->error=LN_N58_ROOT_SCAN_FOREIGN;return false;}
    const uint8_t *digest=frame+32;
    bool found=false;
    for(unsigned n=0;n<s->identities;n++)if(s->seen[n].epoch==record.generation){
        if(!equal(s->seen[n].digest,digest,32)){s->error=LN_N58_ROOT_SCAN_CONFLICT;return false;}
        found=true;break;
    }
    if(!found){
        if(s->identities>=3*126u){s->error=LN_N58_ROOT_SCAN_ARGUMENT;return false;}
        struct ln_n58_root_identity *id=s->seen+s->identities++;id->epoch=record.generation;
        for(unsigned n=0;n<32;n++)id->digest[n]=digest[n];
    }
    if(record.generation>s->latest.generation){
        s->latest=record;s->latest_mask=s->latest_pristine_mask=0;
        for(unsigned n=0;n<3;n++)s->latest_page[n]=0;
        for(unsigned n=0;n<32;n++)s->latest_digest[n]=digest[n];
    }
    if(record.generation==s->latest.generation){
        unsigned bit=1u<<member;s->latest_mask|=bit;
        if(status==LN_N58_ROOT_FRAME){
            s->latest_pristine_mask|=bit;s->latest_page[member]=ordinal+1u;
        }else if(!(s->latest_pristine_mask&bit))s->latest_page[member]=ordinal+1u;
    }
    return true;
}
bool ln_n58_root_scan_finish(struct ln_n58_root_scan *s){
    if(!s||((uintptr_t)s&7u)||(uintptr_t)s>UINTPTR_MAX-sizeof(*s)||s->error||s->complete)return false;
    if(!s->capacity||s->capacity>126u||s->next!=3u*s->capacity){s->error=LN_N58_ROOT_SCAN_ORDER;return false;}
    if(!s->latest.generation){s->error=LN_N58_ROOT_SCAN_EMPTY;return false;}
    for(unsigned n=0;n<3;n++){
        if(s->high_water[n]>s->capacity){s->error=LN_N58_ROOT_SCAN_ARGUMENT;return false;}
        s->free_pages[n]=s->capacity-s->high_water[n];
    }
    s->complete=true;return true;
}
