#include "native_apple_restore.h"
#include "boot_page.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    return span(a,an)&&span(b,bn)&&((uintptr_t)a+an<=(uintptr_t)b||(uintptr_t)b+bn<=(uintptr_t)a);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static void copy(uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)a[i]=b[i];}
static bool all(const uint8_t *a,unsigned n,unsigned v){for(unsigned i=0;i<n;i++)if(a[i]!=v)return false;return true;}
static void sha(const uint8_t *p,unsigned n,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,out);
}
static bool fail(struct ln_n58_apple_restore *r,unsigned why,bool unsafe){
    r->error=why;r->phase=LN_N58_APPLE_RESTORE_FAILED;r->active=false;r->unsafe_latched|=unsafe;return false;
}
static bool result(struct ln_n58_apple_restore *r,enum ln_n58_recovery_read_result status){
    return status==LN_N58_RECOVERY_READ_IDLE?true:fail(r,3,status!=LN_N58_RECOVERY_READ_FAILED);
}
static bool cache_valid(struct ln_n58_apple_restore *r){
    uint8_t digest[32];sha(r->prefix,r->prefix_bytes,digest);return equal(digest,r->apple_sha256,32);
}
static bool pristine(const struct ln_n58_recovery_region *region,uint32_t epoch){
    if(!region->complete||region->active||region->error||region->unsafe_latched||
       region->prefix_good!=15u||region->prefix_bad||region->unreadable||region->primary_tail_bad||
       !ln_n58_recovery_root_scan_closed(&region->scan,epoch))return false;
    for(unsigned n=0;n<4;n++)if(region->corrected[n]||region->prefix_corrected[n])return false;
    return true;
}
bool ln_n58_apple_restore_begin(struct ln_n58_apple_restore *r,
    const struct ln_n58_recovery_installation *installation,const struct ln_n58_recovery_region *region,
    const struct ln_n58_apple_restore_io *io,uint8_t *prefix,unsigned capacity,
    struct ln_n58_apple_restore_work *w,uint32_t epoch,uint32_t now,uint32_t timeout){
    const void *p[]={r,installation,region,io,prefix,w};
    const unsigned sizes[]={sizeof(*r),sizeof(*installation),sizeof(*region),sizeof(*io),capacity,sizeof(*w)};
    if(!capacity||capacity>0x25200u)return false;
    for(unsigned n=0;n<6;n++)for(unsigned j=0;j<n;j++)if(!separate(p[n],sizes[n],p[j],sizes[j]))return false;
    if(!span(r,sizeof(*r))||!span(w,sizeof(*w))||r->started||r->unsafe_latched||
       ((uintptr_t)r&7u)||((uintptr_t)w&7u)||!epoch||epoch==UINT32_MAX||!timeout||timeout>0x7fffffffu||
       !io->read||!io->program||!io->erase||!io->idle||!pristine(region,region->epoch)||
       !ln_n58_recovery_installation_matches(installation,&region->scan.latest))return false;
    const struct ln_n58_journal_root *head=&region->scan.latest.state;
    if(head->primary_bank!=0u||head->apple_bytes<1536u||head->apple_bytes>capacity||
       head->boot.attempt_pending||head->boot.candidate_slot!=LINNET_BOOT_NO_SLOT||head->boot.confirmed_slot>1u||
       (head->physical_bytes!=4224u&&head->physical_bytes!=4314u))return false;
    uint8_t *zero=(uint8_t *)r;for(unsigned n=0;n<sizeof(*r);n++)zero[n]=0;
    copy((uint8_t *)&r->io,(const uint8_t *)io,sizeof(*io));
    r->work=w;r->prefix=prefix;r->epoch=epoch;r->deadline=now+timeout;
    r->phase=LN_N58_APPLE_RESTORE_SCAN;r->physical_bytes=head->physical_bytes;
    r->prefix_bytes=head->apple_bytes;r->started=r->active=true;
    copy((uint8_t *)&w->expected,(const uint8_t *)&region->scan.latest,sizeof(w->expected));
    copy(r->closed_sha256,region->scan.latest_digest,32);copy(r->apple_sha256,head->apple_sha256,32);
    w->region=(struct ln_n58_recovery_region){0};
    if(!ln_n58_recovery_region_begin(&w->region,&w->expected,epoch,w->projection))return fail(r,1,false);
    ln_sha256_init(&w->physical);
    return true;
}
static bool read_page(struct ln_n58_apple_restore *r,unsigned ce,unsigned row){
    return result(r,r->io.read(r->io.context,ce,row,r->work->raw,r->physical_bytes));
}
static bool encoded(struct ln_n58_apple_restore *r){
    struct ln_n58_apple_restore_work *w=r->work;
    unsigned offset=r->row*1536u;
    for(unsigned n=0;n<1536u;n++)w->logical[n]=offset+n<r->prefix_bytes?r->prefix[offset+n]:0;
    return ln_n58_boot_page_encode(w->logical,w->encoded,r->physical_bytes);
}
bool ln_n58_apple_restore_poll(struct ln_n58_apple_restore *r,uint32_t now){
    if(!r||!r->started||!r->active||r->complete||r->unsafe_latched||!r->work)return false;
    if((int32_t)(now-r->deadline)>=0)return fail(r,2,false);
    struct ln_n58_apple_restore_work *w=r->work;
    if(r->phase==LN_N58_APPLE_RESTORE_SCAN){
        unsigned role=r->row/128u,row=r->row%128u;
        if(role>=4u)return fail(r,7,false);
        unsigned ce=role?w->expected.state.anchor_bank[role-1u]:w->expected.state.primary_bank;
        if(!read_page(r,ce,row))return false;
        ln_sha256_update(&w->physical,w->raw,r->physical_bytes);
        if(!ln_n58_recovery_region_page(&w->region,r->epoch,role,row,LN_N58_REGION_READ,
            w->raw,w->logical,w->projection))return fail(r,4,w->region.unsafe_latched);
        unsigned offset=row*1536u;
        if(role&&offset<r->prefix_bytes){
            unsigned n=r->prefix_bytes-offset;if(n>1536u)n=1536u;
            if(role==1u)copy(r->prefix+offset,w->logical,n);
            else if(!equal(r->prefix+offset,w->logical,n))return fail(r,5,false);
        }
        r->row++;
        if(row==127u){ln_sha256_finish(&w->physical,r->preimage_sha256[ce]);ln_sha256_init(&w->physical);}
        if(r->row==512u){
            if(!ln_n58_recovery_region_finish(&w->region,r->epoch)||!pristine(&w->region,r->epoch)||
               !equal(w->region.scan.latest_digest,r->closed_sha256,32)||!cache_valid(r))return fail(r,6,false);
            r->row=0;r->phase=LN_N58_APPLE_RESTORE_PROBE;
        }
        return true;
    }
    if(r->phase==LN_N58_APPLE_RESTORE_IDLE){
        if(r->verified!=15u||!result(r,r->io.idle(r->io.context)))return fail(r,14,r->unsafe_latched);
        r->phase=LN_N58_APPLE_RESTORE_DONE;r->active=false;r->complete=true;return true;
    }
    if(r->target>=4u||r->row>=128u)return fail(r,7,false);
    if(r->phase==LN_N58_APPLE_RESTORE_PROBE){
        if(!read_page(r,r->target,r->row))return false;
        ln_sha256_update(&w->physical,w->raw,r->physical_bytes);
        if(++r->row==128u){
            uint8_t digest[32];ln_sha256_finish(&w->physical,digest);
            if(!equal(digest,r->preimage_sha256[r->target],32)||!cache_valid(r)||
               (r->target&&!(r->verified&1u)))return fail(r,8,false);
            r->row=0;r->phase=LN_N58_APPLE_RESTORE_ERASE;
        }
        return true;
    }
    if(r->phase==LN_N58_APPLE_RESTORE_ERASE){
        if(!cache_valid(r))return fail(r,11,false);
        if(!result(r,r->io.erase(r->io.context,r->target)))return false;
        r->phase=LN_N58_APPLE_RESTORE_BLANK;return true;
    }
    if(r->phase==LN_N58_APPLE_RESTORE_BLANK){
        if(!read_page(r,r->target,r->row))return false;
        if(!all(w->raw,r->physical_bytes,255u))return fail(r,9,false);
        if(++r->row==128u){r->row=0;r->phase=LN_N58_APPLE_RESTORE_PREPARE;}
        return true;
    }
    if(r->phase==LN_N58_APPLE_RESTORE_PREPARE){
        if(!encoded(r))return fail(r,15,false);
        if(!read_page(r,r->target,r->row))return false;
        if(!all(w->raw,r->physical_bytes,255u))return fail(r,10,false);
        r->phase=LN_N58_APPLE_RESTORE_PROGRAM;return true;
    }
    if(r->phase==LN_N58_APPLE_RESTORE_PROGRAM){
        if(!result(r,r->io.program(r->io.context,r->target,r->row,w->encoded,r->physical_bytes)))return false;
        r->row++;
        if(r->row==128u){
            if(!cache_valid(r))return fail(r,11,false);
            r->row=0;r->phase=LN_N58_APPLE_RESTORE_VERIFY;
        }else r->phase=LN_N58_APPLE_RESTORE_PREPARE;
        return true;
    }
    if(r->phase==LN_N58_APPLE_RESTORE_VERIFY){
        if(!encoded(r))return fail(r,15,false);
        if(!read_page(r,r->target,r->row))return false;
        if(!equal(w->raw,w->encoded,r->physical_bytes))return fail(r,12,false);
        if(++r->row==128u){
            if(!cache_valid(r))return fail(r,11,false);
            r->verified|=1u<<r->target;r->row=0;
            if(++r->target==4u)r->phase=LN_N58_APPLE_RESTORE_IDLE;
            else{ln_sha256_init(&w->physical);r->phase=LN_N58_APPLE_RESTORE_PROBE;}
        }
        return true;
    }
    return fail(r,13,false);
}
