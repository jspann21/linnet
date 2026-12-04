#include "volume_raw_source.h"
#include "native_recovery_rebind.h"
#include "boot/include/linnet_bytes.h"
#if (defined(LINNET_N58_RAW_SOURCE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)) || defined(LINNET_N58_BOOT_RAW_SOURCE_CANDIDATE)
#include "nand_policy.h"
#if defined(LINNET_N58_RAW_SOURCE_CANDIDATE) && defined(LINNET_N58_NAND_WRITE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#define RAW_WRITER_ENABLED 1
#include "native_wal_publish.h"
#include "native_wal_mount.h"
#include "native_wal_io.h"
#include "native_wal_reclaim.h"
#include "volume_initial.h"
#include "boot_page.h"
#include "boot/include/sha256.h"
#include "native_wal_verify.h"
#include "nand_write.h"
#include "recovery_region.h"
#include "recovery_root_publish.h"
#include "native_wal_update.h"
#include "native_wal_boot.h"
#include "native_wal_merge.h"
#include "native_root_rebuild.h"
#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)
#include "recovery_drain_controller.h"
#include "media_page.h"
#define STOCK_CONTROLLER_WRITER 1
static struct ln_n58_drain_controller_work *drain_controller;
static struct ln_n58_drain_save *drain_save;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "hal/s5l8720/native_boot.h"
#endif
static struct {
    struct ln_n58_wal_mount *mount;
    struct ln_n58_wal_update *update;
    struct ln_n58_wal_boot *boot;
    struct ln_n58_recovery_root desired;
    struct ln_n58_recovery_region region;
    struct ln_n58_recovery_scan maps;
    struct ln_n58_context_scan context;
    struct ln_n58_recovery_root_publish publisher;
    struct ln_n58_recovery_root_publish_work work;
    struct ln_n58_recovery_boot_work boot_work;
    uint8_t wire[4096],projection[4096],map[LN_N58_RECOVERY_MAP_MAX],init[4096];
    uint8_t raw[4352],verify[4352],frame[1536],fragment[1404],claim[32],digest[32],source_sha256[32];
    uint8_t mount_binding_sha256[32],source_binding_sha256[32],image_binding_sha256[32];
    uint32_t epoch,scan_epoch,phase,error,next,sequence;
    bool active,complete,repair,offer,reset,attempt,healthy;
} activation;
static struct {
    struct ln_n58_wal_mount *mount;
    const struct ln_n58_closed_root_authority *closed;
    const struct ln_n58_recovery_installation *installation;
    struct ln_n58_recovery_region region;
    struct ln_n58_recovery_scan maps;
    struct ln_n58_context_scan context;
    struct ln_n58_recovery_root_publish publisher;
    struct ln_n58_recovery_root_publish_work publish_work;
    struct ln_n58_root_gc_work proposal_work;
    struct ln_n58_root_gc_proposal proposal;
    struct ln_n58_recovery_checkpoint audit;
    union {
        struct {uint8_t map[LN_N58_RECOVERY_MAP_MAX],init[4096];};
        struct ln_n58_root_gc_work closed_proof;
    };
    uint8_t projection[4096],lineage[3][1536];
    uint32_t lineage_mask;
    uint8_t raw[4352],verify[4352],frame[1536],fragment[1404],claim[32],parent[32],digest[32],parent_fields[32];
    uint32_t epoch,scan_epoch,phase,error,next,sequence,operation;
    bool active,complete;
} native_gc
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    /* CPU state and copied readback only. The normal startup zeroes this
     * dedicated CPU owner region before use; DMA allocations stay in
     * their existing NAND reservations. No lifetime aliases a media cache. */
    __attribute__((section(".native_owner"),aligned(32)))
#endif
    ;
static struct ln_n58_native_rebind *rebind_owner;
#endif
extern void ln_n58_nand_identify(uint8_t out[64]);
extern bool ln_n58_nand_dma_idle(void);
extern bool ln_n58_memory_available(void);
static struct {
    struct ln_n58_recovery_source *source;
    uint32_t epoch,blocks,bytes;
    uint8_t ids[64];
    bool active,unsafe;
#ifdef RAW_WRITER_ENABLED
    struct ln_n58_wal_writer *writer;
    const struct ln_n58_wal_merge_copy *merge;
    const struct ln_n58_wal_data *merge_data;
    const struct ln_n58_root_rebuild *rebuild;
    const struct ln_n58_root_rebuild_work *closed_work;
    const struct ln_n58_closed_root_authority *closed;
    const struct ln_n58_recovery_root_scan *head;
    const uint8_t *init,*map;
    unsigned map_bytes,units;
    uint32_t write_epoch,root_admission_epoch;
    bool write_failed;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    uint32_t reclaim_epoch,erase_count;
    uint8_t erase_digest[32];
#ifdef LINNET_IMAGE_OS
    unsigned tracked_metadata;
    uint32_t unmodified[3],modified[3];
    uint32_t census_unmodified[3],census_modified[3];
#endif
#endif
    struct {_Alignas(4) uint16_t block;uint8_t ce,role;} unit[LN_N58_CONTEXT_INIT_UNITS];
    struct ln_n58_recovery_pins pins;
    uint8_t root_sha256[32],root_fields_sha256[32],init_sha256[32],map_sha256[32];
    uint8_t wire[4096],projection[4096];
    struct ln_n58_recovery_root closing;
    unsigned close_attempted;
    uint32_t close_epoch;
    _Alignas(32) uint8_t close_raw[4352];
    uint8_t close_frame[1536];
#endif
} owner;
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool geometry(uint32_t id,unsigned blocks,unsigned spare){
    bool found=false;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++){
        const struct ln_n58_nand_profile *p=ln_n58_nand_profiles+n;
        if(p->id==id){if(p->blocks!=blocks||p->spare!=spare)return false;found=true;}
    }
    return found;
}
static enum ln_n58_recovery_read_result uncertain(void){
    owner.unsafe=true;if(owner.source)owner.source->unsafe_latched=true;
#ifdef RAW_WRITER_ENABLED
    if(owner.writer)owner.writer->unsafe_latched=true;
#endif
    ln_n58_volume_raw_quarantine(&owner);return LN_N58_RECOVERY_READ_UNCERTAIN;
}
static enum ln_n58_recovery_read_result read(void *context,unsigned ce,uint32_t row,uint8_t *out,unsigned bytes){
    if(context!=(void *)(uintptr_t)owner.epoch||!owner.active||!owner.source)return LN_N58_RECOVERY_READ_UNCERTAIN;
    if(owner.unsafe||owner.source->epoch!=owner.epoch||
       !owner.source->active||owner.source->unsafe_latched||!ln_n58_nand_dma_idle())return uncertain();
    if(ce>=4u||row>=owner.blocks*128u||bytes!=owner.bytes||
       !separate(out,bytes,&owner,sizeof(owner))||!separate(out,bytes,owner.source,sizeof(*owner.source)))return LN_N58_RECOVERY_READ_FAILED;
#ifdef RAW_WRITER_ENABLED
    if(activation.active&&out!=activation.raw&&out!=activation.verify)return LN_N58_RECOVERY_READ_FAILED;
    if(rebind_owner&&rebind_owner->active&&out!=rebind_owner->raw&&out!=rebind_owner->verify)return LN_N58_RECOVERY_READ_FAILED;
    if(owner.writer&&owner.closed&&(!owner.rebuild||!owner.closed_work||
       owner.rebuild->work!=owner.closed_work||owner.rebuild->closed!=owner.closed||out!=owner.closed_work->raw)){
        owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
    }
    if(owner.writer&&(!separate(out,bytes,owner.writer,sizeof(*owner.writer))||
       !separate(out,bytes,owner.head,sizeof(*owner.head))||
       (owner.closed?(!separate(out,bytes,owner.closed,sizeof(*owner.closed))||
           !separate(out,bytes,owner.closed->region,sizeof(*owner.closed->region))||
           !separate(out,bytes,owner.closed->installation,sizeof(*owner.closed->installation))):
           (!separate(out,bytes,owner.init,4096)||!separate(out,bytes,owner.map,owner.map_bytes)))))return LN_N58_RECOVERY_READ_FAILED;
#endif
    uint32_t status=ln_n58_volume_raw_read(&owner,ce,row,bytes,out);
    if(status!=1u||!ln_n58_nand_dma_idle())return uncertain();
    return LN_N58_RECOVERY_READ_IDLE;
}
bool ln_n58_volume_raw_source_open(struct ln_n58_recovery_source *s,const struct ln_n58_journal_root *r,uint32_t epoch){
#ifdef RAW_WRITER_ENABLED
    if(rebind_owner)return false;
#endif
    if(!span(s,sizeof(*s))||!span(r,sizeof(*r))||((uintptr_t)s&3u)||((uintptr_t)r&7u)||
       !separate(s,sizeof(*s),r,sizeof(*r))||!separate(s,sizeof(*s),&owner,sizeof(owner))||
       !separate(r,sizeof(*r),&owner,sizeof(owner))||s->active||s->unsafe_latched||owner.active||owner.unsafe||
       !epoch||epoch==UINT32_MAX||epoch<=owner.epoch||epoch<=s->epoch||
       (r->physical_blocks!=4096u&&r->physical_blocks!=8192u)||
       (r->physical_bytes!=4224u&&r->physical_bytes!=4314u)||!ln_n58_memory_available()||!ln_n58_nand_dma_idle())return false;
    if(!ln_n58_volume_raw_claim(&owner))return false;
    owner.source=s;owner.epoch=epoch;owner.blocks=r->physical_blocks;owner.bytes=r->physical_bytes;
    *s=(struct ln_n58_recovery_source){.epoch=epoch};
    ln_n58_nand_identify(owner.ids);
    if(!ln_n58_nand_dma_idle()){(void)uncertain();return false;}
    /* The identification routine reports0 on success. Its PIO/reset/address
     * failure stages are1..4, distinct from raw_window's success value1. */
    for(unsigned ce=0;ce<4;ce++)if(ln_read_le32(owner.ids+16u*ce)!=0u){(void)uncertain();return false;}
    for(unsigned ce=0;ce<4;ce++){
        const uint8_t *id=owner.ids+16u*ce+4;
        if(!geometry(ln_read_le32(id),r->physical_blocks,r->physical_bytes-4096u)||
           !ln_bytes_equal(id,r->chip_id[ce],12)){
            if(!ln_n58_volume_raw_release(&owner)){(void)uncertain();return false;}
            owner.source=0;return false;
        }
    }
    /* A saved callback context from a closed lifetime must not alias a later
     * session through the same mutable static owner address. Epoch never wraps;
     * this opaque context is a lifetime fence, not authentication/authority. */
    owner.active=true;s->read=read;s->context=(void *)(uintptr_t)epoch;return true;
}
bool ln_n58_volume_raw_source_close(struct ln_n58_recovery_source *s){
#ifdef RAW_WRITER_ENABLED
    if(owner.writer||activation.active||native_gc.active)return false;
    if(rebind_owner&&rebind_owner->active)return false;
#ifdef STOCK_CONTROLLER_WRITER
    if(drain_controller||drain_save)return false;
#endif
#endif
    if(!span(s,sizeof(*s))||((uintptr_t)s&3u)||owner.source!=s||!owner.active||owner.unsafe||
       s->context!=(void *)(uintptr_t)owner.epoch||s->read!=read||s->epoch!=owner.epoch||s->active||s->unsafe_latched||
       !ln_n58_nand_dma_idle()||!ln_n58_volume_raw_release(&owner))return false;
    s->read=0;s->context=0;owner.active=false;owner.source=0;
#ifdef RAW_WRITER_ENABLED
    rebind_owner=0;owner.closed=0;
#endif
    return true;
}
#ifdef RAW_WRITER_ENABLED
static void hash(const void *p,unsigned bytes,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,out);
}
static bool equal(const void *a,const void *b,unsigned bytes){return ln_bytes_equal(a,b,bytes)!=0;}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* Record the physical operands delivered to the controller independently of
 * the reclaimer's victim list. A DATA program disqualifies this entire epoch. */
static void erase_digest_step(uint8_t digest[32],unsigned ce,unsigned block){
    uint32_t tuple[]={ce,block};
    struct ln_sha256 h;ln_sha256_init(&h);
    ln_sha256_update(&h,digest,32);ln_sha256_update(&h,(const uint8_t *)tuple,sizeof(tuple));ln_sha256_finish(&h,digest);
}
bool ln_n58_volume_raw_reclaim_matches(const struct ln_n58_wal_reclaim *r){
    if(!r||!r->live||!r->data_mode||!r->complete||r->active||r->error||r->unsafe_latched||
       !owner.active||owner.unsafe||!owner.writer||owner.writer!=r->live->writer||
       owner.write_failed||owner.merge||owner.rebuild||activation.active||native_gc.active||
       owner.reclaim_epoch!=r->epoch||owner.epoch!=r->epoch||owner.write_epoch!=r->epoch||
       r->units>80u||!r->units||r->victim!=r->units||r->erased!=r->verified||
       owner.erase_count!=r->erased||!ln_n58_nand_dma_idle())return false;
    uint8_t digest[32]={0};unsigned count=0;
    for(unsigned n=0;n<r->units;n++)if(r->victims[n/32u]&(1u<<(n%32u))){
        erase_digest_step(digest,r->tuple[n].ce,r->tuple[n].block);count++;
    }
    return count==r->erased&&equal(digest,owner.erase_digest,32);
}
#endif
static bool pins_equal(const struct ln_n58_recovery_pins *a,const struct ln_n58_recovery_pins *b){
    return a->complete&&b->complete&&a->banks==b->banks&&a->physical_blocks==b->physical_blocks&&
        a->protected_blocks==b->protected_blocks&&equal(a->blocks,b->blocks,sizeof(a->blocks))&&
        equal(a->installation_id,b->installation_id,32)&&equal(a->mount_nonce,b->mount_nonce,32)&&
        equal(a->map_sha256,b->map_sha256,32)&&equal(a->recovery_sha256,b->recovery_sha256,32);
}
static enum ln_n58_recovery_read_result write_program(void *,unsigned,uint32_t,const uint8_t *,unsigned);
static enum ln_n58_recovery_read_result write_erase(void *,unsigned,unsigned);
static enum ln_n58_recovery_read_result write_idle(void *);
static enum ln_n58_recovery_read_result rebuild_program(void *,unsigned,uint32_t,const uint8_t *,unsigned);
static enum ln_n58_recovery_read_result rebuild_erase(void *,unsigned,unsigned);
static enum ln_n58_recovery_read_result rebuild_idle(void *);
static bool material_current(void){
    const struct ln_n58_recovery_root_scan *h=owner.head;
    if(!h->complete||h->active||h->error||h->unsafe_latched||h->epoch!=owner.root_admission_epoch||
       h->latest_mask!=7u||h->latest_pristine_mask!=7u||h->unreadable_mask||
       !equal(h->latest_digest,owner.root_sha256,32))return false;
    return ln_n58_wal_matches(&h->latest,sizeof(h->latest),owner.root_fields_sha256)&&
        ln_n58_wal_matches(owner.init,4096,owner.init_sha256)&&
        ln_n58_wal_matches(owner.map,owner.map_bytes,owner.map_sha256);
}
static enum ln_n58_recovery_read_result write_current(void *context){
    /* Delayed callbacks from a retired epoch cannot touch a newer owner. */
    if(context!=(void *)(uintptr_t)owner.epoch||!owner.active||!owner.source||!owner.writer)
        return LN_N58_RECOVERY_READ_UNCERTAIN;
    struct ln_n58_wal_writer *w=owner.writer;struct ln_n58_recovery_source *s=owner.source;
    if(owner.unsafe||w->source!=s||!w->frozen||!w->active||w->unsafe_latched||
       w->consumed_epoch!=owner.epoch||w->program!=write_program||w->erase!=write_erase||w->idle!=write_idle||
       s->epoch!=owner.epoch||s->read!=read||s->context!=context||!s->active||s->unsafe_latched||
       !ln_n58_nand_dma_idle()||!material_current())return uncertain();
    return owner.write_failed?LN_N58_RECOVERY_READ_FAILED:LN_N58_RECOVERY_READ_IDLE;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static void note_mutation(unsigned unit){
    if(!owner.tracked_metadata||unit>=LN_N58_CONTEXT_INIT_UNITS)return;
    uint32_t bit=1u<<(unit%32u);
    owner.unmodified[unit/32u]&=~bit;
    owner.modified[unit/32u]|=bit;
    owner.census_unmodified[unit/32u]&=~bit;
    owner.census_modified[unit/32u]|=bit;
}
bool ln_n58_volume_raw_recheck_units(const struct ln_n58_wal_mount *m,const struct ln_n58_wal_merge_copy *merge,
    bool since_census,uint32_t blank[3],uint32_t changed[3]){
    if(!m||!m->work||!owner.tracked_metadata||owner.tracked_metadata>LN_N58_WAL_UNITS||
       owner.units>LN_N58_CONTEXT_INIT_UNITS||owner.tracked_metadata>owner.units||
       !owner.active||owner.unsafe||owner.write_failed||owner.merge!=merge||owner.rebuild||
       activation.active||native_gc.active||!owner.writer||!owner.head||m->root!=owner.head||
       !owner.source||m->source!=owner.source||m->epoch!=owner.epoch||owner.write_epoch!=owner.epoch||
       owner.writer->source!=owner.source||owner.writer->active||owner.writer->unsafe_latched||
       owner.writer->consumed_epoch!=owner.epoch||owner.source->active||owner.source->unsafe_latched||
       owner.source->epoch!=owner.epoch||owner.source->context!=(void *)(uintptr_t)owner.epoch||
       owner.source->read!=read||owner.writer->program!=write_program||owner.writer->erase!=write_erase||
       owner.writer->idle!=write_idle||!ln_n58_nand_dma_idle()||!material_current())return false;
    if(since_census&&(merge||owner.root_admission_epoch!=(m->root_admission_epoch?m->root_admission_epoch:m->epoch)))return false;
    if(merge&&(owner.merge_data!=&m->work->data||merge->data!=owner.merge_data||merge->writer!=owner.writer||
       merge->epoch!=owner.epoch||!merge->started||!merge->complete||!merge->handed_off||
       merge->phase!=LN_N58_MERGE_READY||merge->page!=512u||merge->active||merge->canceled||merge->error||merge->unsafe_latched))return false;
    const struct ln_n58_wal_mount_work *w=m->work;
    if(w->policy.units!=owner.tracked_metadata||w->data.overlay.units!=owner.units-owner.tracked_metadata)return false;
    for(unsigned i=0;i<3u;i++){
        if(owner.unmodified[i]!=~owner.modified[i]||(since_census&&
           (owner.census_unmodified[i]!=~owner.census_modified[i]||(owner.modified[i]&~owner.census_modified[i]))))return false;
        blank[i]=changed[i]=0;
    }
    for(unsigned i=0;i<owner.units;i++){
        bool touched=(owner.modified[i/32u]&(1u<<(i%32u)))!=0;
        if(i<owner.tracked_metadata){
            if(owner.unit[i].role!=LN_N58_CONTEXT_METADATA||owner.unit[i].ce!=w->policy.unit[i].ce||
               owner.unit[i].block!=w->policy.unit[i].block)return false;
            if(!touched)blank[i/32u]|=1u<<(i%32u);
        }else{
            unsigned n=i-owner.tracked_metadata;
            if(owner.unit[i].role!=LN_N58_CONTEXT_DATA||owner.unit[i].ce!=w->data.unit[n].ce||
               owner.unit[i].block!=w->data.unit[n].block)return false;
            if(touched||(since_census&&(owner.census_modified[i/32u]&(1u<<(i%32u)))))changed[n/32u]|=1u<<(n%32u);
        }
    }
    return true;
}
#else
#define note_mutation(unit) ((void)0)
#endif
static unsigned write_target(unsigned ce,uint32_t row){
    if(ce>=4u||row<128u||row>=owner.blocks*128u||ln_n58_recovery_pins_protected(&owner.pins,ce,row))return 0;
    for(unsigned n=0;n<owner.units;n++)if(owner.unit[n].ce==ce&&owner.unit[n].block==row/128u){
        note_mutation(n);
        return owner.unit[n].role;
    }
    return 0;
}
static enum ln_n58_recovery_read_result write_result(uint32_t status){
    if(status==6u||!ln_n58_nand_dma_idle())return uncertain();
    if(status==1u)return LN_N58_RECOVERY_READ_IDLE;
    if(status!=64u&&status!=66u&&status!=81u&&status!=83u&&status!=85u)return uncertain();
    owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
}
static enum ln_n58_recovery_read_result write_program(void *context,unsigned ce,uint32_t row,const uint8_t *raw,unsigned bytes){
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    ln_n58_nand_write_fault_begin(ce,row,raw,bytes);
#endif
    enum ln_n58_recovery_read_result state=write_current(context);if(state!=LN_N58_RECOVERY_READ_IDLE)return state;
    if(owner.close_epoch==owner.epoch){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    unsigned role=write_target(ce,row);
    if(bytes!=owner.bytes||!role||!separate(raw,bytes,&owner,sizeof(owner))||
       !separate(raw,bytes,owner.source,sizeof(*owner.source))||
       !separate(raw,bytes,owner.writer,sizeof(*owner.writer))){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
#ifdef LINNET_N58_RAM_QUARANTINE
    /* The one-shot retirement owner can only append BASE and lease frames.
     * DATA, HEAD, boot-tail and controller writes are unavailable here. */
    if(role!=LN_N58_CONTEXT_METADATA||bytes<10u||(raw[9]!=0xb2u&&raw[9]!=0xb4u)){
        owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
    }
#endif
    bool initial=owner.head->latest.native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL;
    if(owner.merge){
        const struct ln_n58_wal_merge_copy *m=owner.merge;
        bool retained=m->started&&m->writer==owner.writer&&m->data==owner.merge_data&&
            m->epoch==owner.epoch&&!m->error&&!m->canceled&&!m->unsafe_latched;
        bool closed=role==LN_N58_CONTEXT_DATA&&retained&&!m->handed_off&&m->active&&!m->complete&&
            m->phase==LN_N58_MERGE_PROGRAM&&m->page<512u&&ce==(m->page&3u)&&
            row==(uint32_t)m->destination[ce]*128u+m->page/4u&&raw==m->work->encoded&&
            raw[8]==255u&&raw[9]==0x41u&&ln_read_le32(raw)==m->logical*512u+m->page&&
            ln_read_le32(raw+4)==m->sequence;
        bool publication=role==LN_N58_CONTEXT_METADATA&&retained&&m->handed_off&&
            !m->active&&m->complete&&m->phase==LN_N58_MERGE_READY&&m->page==512u&&
            (raw[9]==0xb2u||raw[9]==0xb4u);
        if(!closed&&!publication){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    }else if((role==LN_N58_CONTEXT_DATA&&(raw[9]!=0xb1u||initial))||
       (role==LN_N58_CONTEXT_METADATA&&(raw[9]!=0xb2u&&raw[9]!=0xb4u&&(raw[9]!=0xb3u||initial)))){
        owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
    }
    if(role==LN_N58_CONTEXT_DATA){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
        owner.reclaim_epoch=0;
#endif
        return write_result(ln_n58_volume_raw_program_data(&owner,ce,row,bytes,owner.head->latest.state.parity[ce],raw));
    }
    return write_result(ln_n58_volume_raw_program(&owner,ce,row,bytes,raw));
}
static enum ln_n58_recovery_read_result write_erase(void *context,unsigned ce,unsigned block){
    enum ln_n58_recovery_read_result state=write_current(context);if(state!=LN_N58_RECOVERY_READ_IDLE)return state;
#ifdef LINNET_N58_RAM_QUARANTINE
    (void)ce;(void)block;owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
#endif
    if(owner.merge){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    if(owner.close_epoch==owner.epoch){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    unsigned role=block<owner.blocks?write_target(ce,(uint32_t)block*128u):0;
    if(!role||(owner.head->latest.native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL&&role!=LN_N58_CONTEXT_METADATA)){
        owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
    }
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(role==LN_N58_CONTEXT_DATA&&owner.reclaim_epoch==owner.epoch){
        if(owner.erase_count>=80u)owner.reclaim_epoch=0;
        else{erase_digest_step(owner.erase_digest,ce,block);owner.erase_count++;}
    }
#endif
    return write_result(ln_n58_volume_raw_erase(&owner,ce,block,owner.bytes));
}
static enum ln_n58_recovery_read_result write_idle(void *context){return write_current(context);}
static bool writer_targets(struct ln_n58_recovery_source *s,const uint8_t *init,bool active,
    const struct ln_n58_wal_data *inventory,__typeof__(owner.unit) targets,unsigned *total){
    unsigned count=0,units=ln_read_le32(init+60);
    if(!units||units>LN_N58_CONTEXT_INIT_UNITS)return false;
    uint8_t sha[32];
    for(unsigned n=0;n<units;n++){
        const uint8_t *u=init+512u+8u*n;
        if(active&&u[5]!=LN_N58_CONTEXT_METADATA)continue;
        targets[count++]=(__typeof__(targets[0])){.block=ln_read_le16(u),.ce=u[4],.role=u[5]};
    }
    if(active){
        if(!inventory||!inventory->complete||inventory->active||inventory->error||inventory->unsafe_latched||
           inventory->source!=s||inventory->epoch!=s->epoch||inventory->init!=init||
           !pins_equal(&owner.pins,inventory->pins)||!inventory->overlay.units||
           inventory->overlay.units>LN_N58_CONTEXT_INIT_UNITS-count)return false;
        hash(inventory->base->wire,inventory->base->bytes,sha);
        if(!equal(sha,inventory->base_sha256,32))return false;
        hash(inventory->overlay.wire,inventory->overlay.bytes,sha);
        if(!equal(sha,inventory->overlay_sha256,32))return false;
        for(unsigned n=0;n<inventory->overlay.units;n++){
            struct ln_n58_wal_data_unit u;uint16_t pb;
            if(!ln_n58_wal_data_allocator_unit(inventory,n,&u)||u.phase==LN_N58_WAL_DATA_RETIRED||
               inventory->base->section[6][u.virtual_block]||
               !ln_n58_wal_baseline_physical(inventory->base,u.ce,u.virtual_block,&pb)||pb!=u.block||
               ln_n58_recovery_pins_protected(&owner.pins,u.ce,(uint32_t)u.block*128u))return false;
            for(unsigned before=0;before<count;before++)if(targets[before].ce==u.ce&&targets[before].block==u.block)return false;
            targets[count++]=(__typeof__(targets[0])){.block=u.block,.ce=u.ce,.role=LN_N58_CONTEXT_DATA};
        }
    }
    *total=count;return true;
}
static bool writer_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_recovery_root_scan *h,const uint8_t *init,const uint8_t *map,unsigned bytes,bool active,
    const struct ln_n58_recovery_pins *verified_pins,const struct ln_n58_wal_data *inventory){
    const void *v[]={s,w,h,init,map};const unsigned sizes[]={sizeof(*s),sizeof(*w),sizeof(*h),4096,bytes};
    for(unsigned n=0;n<5;n++){
        if(!span(v[n],sizes[n])||!separate(v[n],sizes[n],&owner,sizeof(owner)))return false;
        for(unsigned j=0;j<n;j++)if(!separate(v[n],sizes[n],v[j],sizes[j]))return false;
    }
    if(((uintptr_t)s&3u)||((uintptr_t)w&3u)||((uintptr_t)h&7u)||!bytes||bytes>LN_N58_RECOVERY_MAP_MAX||
       owner.source!=s||!owner.active||owner.unsafe||owner.writer||activation.active||native_gc.active||rebind_owner||owner.write_epoch>=owner.epoch||
       s->epoch!=owner.epoch||s->read!=read||s->context!=(void *)(uintptr_t)owner.epoch||s->active||s->unsafe_latched||
       w->source!=s||!w->frozen||w->active||w->unsafe_latched||w->consumed_epoch>=owner.epoch||w->program||w->idle||w->erase||
       !h->complete||h->active||h->error||h->unsafe_latched||h->epoch!=owner.epoch||h->capacity<8u||h->capacity>126u||
       h->next!=3u*h->capacity||h->latest_mask!=7u||h->latest_pristine_mask!=7u||h->unreadable_mask||
       h->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||
       h->latest.native_ownership!=(active?LN_N58_RECOVERY_NATIVE_ACTIVE:LN_N58_RECOVERY_NATIVE_INITIAL)||
       h->latest.state.physical_blocks!=owner.blocks||h->latest.state.physical_bytes!=owner.bytes||!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==ln_read_le32(owner.ids+4)){
            if(profile)return false;profile=ln_n58_nand_profiles+n;
        }
    if(!profile||!profile->backup_candidate)return false;
    for(unsigned ce=0;ce<4;ce++)if(!equal(owner.ids+16u*ce+4,h->latest.state.chip_id[ce],12)||
        !equal(owner.ids+16u*ce+4,owner.ids+4,12))return false;
    struct ln_n58_context_policy policy;
    if(!ln_n58_context_policy_from_root(&h->latest,&policy)||
       !ln_n58_context_original_admission(&policy,init,h->latest.state.context_sha256)||
       !ln_n58_recovery_root_encode(&h->latest,owner.wire,owner.projection))return false;
    if(ln_read_le32(init+52)!=h->latest.state.control_usn||ln_read_le32(init+56)!=h->latest.state.data_sequence||
       !equal(init+208,h->latest.state.vfl_sha256,128)||!equal(init+336,h->latest.state.factory_sha256,128))return false;
    for(unsigned n=0;n<3;n++)if(ln_read_le16(init+64+2u*n)!=h->latest.state.controls[n])return false;
    uint8_t sha[32];hash(owner.wire,4096,sha);if(!equal(sha,h->latest_digest,32))return false;
    if(bytes!=h->latest.map.bytes||!ln_n58_recovery_map_validate(&policy.recovery,map,bytes,h->latest.map.sha256))return false;
    /* The completed deny set is never cleared or replaced by callback binding. */
    if(owner.pins.complete){
        if(!equal(owner.pins.installation_id,policy.recovery.installation_id,32)||
           !equal(owner.pins.mount_nonce,policy.recovery.mount_nonce,32)||!equal(owner.pins.map_sha256,h->latest.map.sha256,32)||
           !equal(owner.pins.recovery_sha256,policy.recovery.image_sha256,32)||
           owner.pins.banks!=4u||owner.pins.physical_blocks!=owner.blocks)return false;
    }else if(!ln_n58_recovery_pins_build(&owner.pins,&policy.recovery,&h->latest.map,map,bytes))return false;
    if(verified_pins&&!pins_equal(&owner.pins,verified_pins))return false;
    unsigned units=ln_read_le32(init+60);if(!units||units>LN_N58_CONTEXT_INIT_UNITS)return false;
    for(unsigned n=0;n<units;n++){
        const uint8_t *u=init+512u+8u*n;unsigned block=ln_read_le16(u),ce=u[4];
        if(!block||block>=owner.blocks||ce>=4u||(u[5]!=LN_N58_CONTEXT_METADATA&&u[5]!=LN_N58_CONTEXT_DATA)||
           ln_n58_recovery_pins_protected(&owner.pins,ce,(uint32_t)block*128u))return false;
    }
    /* Metadata domains remain INIT-owned. ACTIVE DATA domains instead come
     * from the current fully recovered BASE/HEAD: a completed baseline merge
     * can have exchanged original INIT DATA for former baseline/log groups.
     * Keeping INIT's old DATA list would permit overwriting the new baseline
     * and refuse its safely returned groups. No caller supplies a block list. */
    __typeof__(owner.unit) targets;unsigned count;
    if(!writer_targets(s,init,active,inventory,targets,&count))return false;
    for(unsigned n=0;n<count;n++)owner.unit[n]=targets[n];
    owner.units=count;owner.head=h;owner.init=init;owner.map=map;owner.map_bytes=bytes;owner.write_failed=false;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    owner.reclaim_epoch=active&&inventory?owner.epoch:0u;owner.erase_count=0;
#ifdef LINNET_IMAGE_OS
    owner.tracked_metadata=0;
#endif
    for(unsigned n=0;n<32u;n++)owner.erase_digest[n]=0;
#endif
    hash(&h->latest,sizeof(h->latest),owner.root_fields_sha256);
    for(unsigned n=0;n<32;n++){
        owner.root_sha256[n]=h->latest_digest[n];owner.init_sha256[n]=h->latest.state.context_sha256[n];
        owner.map_sha256[n]=h->latest.map.sha256[n];
    }
    owner.merge=0;owner.merge_data=0;
    owner.root_admission_epoch=h->epoch;owner.write_epoch=owner.epoch;
    owner.writer=w;w->program=write_program;w->erase=write_erase;w->idle=write_idle;
    return true;
}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
bool ln_n58_volume_raw_finish_merge(struct ln_n58_wal_mount *m,struct ln_n58_wal_publish *p,
    const struct ln_n58_wal_merge_copy *copy,struct ln_n58_wal_data *d){
    uint32_t blank[3],changed[3],wanted[3]={0};
    if(!m||!p||!copy||!d||owner.epoch>=UINT32_MAX-1u||p->epoch!=owner.epoch||
       p->writer!=owner.writer||p->data!=&m->work->data||!p->baseline_merged||p->adopted_merge||
       p->mutation_started||p->head_generation||p->reclamation_started||p->data_reclamation_started||
       !ln_n58_wal_publish_lease_current(p)||!p->parts||p->verified_base[0]!=p->parts||
       p->verified_base[1]!=p->parts||p->verified_base[2]!=p->parts||
       !ln_n58_volume_raw_recheck_units(m,copy,false,blank,changed)||!pins_equal(&owner.pins,d->pins)||
       !d->base||d->base->wire!=p->snapshot||d->base->policy!=&p->policy||d->base->work!=&p->work->baseline||
       d->base->bytes!=p->lease.snapshot_bytes||d->overlay.wire!=d->base->overlay.wire||
       !equal(d->base_sha256,p->lease.snapshot_sha256,32)||!ln_n58_wal_data_inventory_current(d)||
       copy->logical>=d->base->logical||d->base->sequence!=copy->sequence||
       ln_read_le16(d->base->section[3]+6u*copy->logical)!=copy->target||
       ln_read_le32(d->base->section[3]+6u*copy->logical+2u)!=copy->sequence)return false;
    unsigned chips=0;
    for(unsigned i=0;i<p->data->overlay.units;i++)if(p->data->unit[i].virtual_block==copy->target){
        const struct ln_n58_wal_data_unit *u=p->data->unit+i;
        if(u->ce>=4u||u->block!=copy->destination[u->ce]||(chips&(1u<<u->ce)))return false;
        chips|=1u<<u->ce;wanted[i/32u]|=1u<<(i%32u);
    }
    __typeof__(owner.unit) targets;unsigned count;
    if(chips!=15u||!equal(changed,wanted,sizeof(changed))||
       !writer_targets(owner.source,owner.init,true,d,targets,&count)||
       count<owner.tracked_metadata||count-owner.tracked_metadata!=d->overlay.units||
       !equal(targets,owner.unit,owner.tracked_metadata*sizeof(targets[0])))return false;
    for(unsigned n=owner.tracked_metadata;n<count;n++){
        if(targets[n].role!=LN_N58_CONTEXT_DATA||targets[n].ce>=4u||
           targets[n].block==copy->destination[targets[n].ce])return false;
    }
    /* The new cookie invalidates both callbacks of the closed-group grant.
     * Install only the independently decoded, newly censused ordinary tuples. */
    __builtin_memcpy(owner.unit,targets,count*sizeof(targets[0]));owner.units=count;
    for(unsigned n=owner.tracked_metadata;n<LN_N58_CONTEXT_INIT_UNITS;n++){
        uint32_t bit=1u<<(n%32u);owner.modified[n/32u]&=~bit;owner.unmodified[n/32u]|=bit;
        owner.census_modified[n/32u]&=~bit;owner.census_unmodified[n/32u]|=bit;
    }
    owner.merge=0;owner.merge_data=0;owner.epoch++;owner.write_epoch=owner.reclaim_epoch=owner.epoch;
    owner.erase_count=0;__builtin_memset(owner.erase_digest,0,sizeof(owner.erase_digest));
    owner.writer->consumed_epoch=owner.source->epoch=owner.epoch;owner.source->context=(void *)(uintptr_t)owner.epoch;
    return true;
}
#endif
bool ln_n58_volume_raw_writer_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_recovery_root_scan *h,const uint8_t *init,const uint8_t *map,unsigned bytes){
    return writer_bind(s,w,h,init,map,bytes,false,0,0);
}
bool ln_n58_volume_raw_writer_bind_mount(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_wal_mount *m){
    if(!span(m,sizeof(*m))||((uintptr_t)m&3u)||!span(m->work,sizeof(*m->work))||
       !m->ready||!m->complete||m->active||m->error||m->unsafe_latched||m->phase!=LN_N58_WAL_MOUNT_READY||
       m->source!=s||!span(s,sizeof(*s))||m->epoch!=s->epoch||!span(m->root,sizeof(*m->root))||
       !equal(m->root_sha256,m->root->latest_digest,32))return false;
    const struct ln_n58_wal_mount_work *a=m->work;
    if(!a->data.complete||a->data.active||a->data.error||a->data.unsafe_latched||a->data.epoch!=m->epoch||a->data.source!=s||
       a->data.base!=&a->baseline||a->data.pins!=&a->pins||a->data.init!=m->init||a->baseline.policy!=&a->policy||
       !a->leases.complete||a->leases.active||a->leases.error||a->leases.unsafe_latched||a->leases.epoch!=m->epoch||
       a->leases.result!=LN_N58_WAL_SCAN_SELECTED||!a->heads.complete||a->heads.active||a->heads.error||
       a->heads.unsafe_latched||a->heads.epoch!=m->epoch||!equal(&a->leases.policy,&a->policy,sizeof(a->policy)))return false;
    /* Admission objects remain retained; callbacks may not overwrite the mount. */
    if(!separate(w,sizeof(*w),m,sizeof(*m))||!separate(w,sizeof(*w),a,sizeof(*a)))return false;
    if(!writer_bind(s,w,m->root,m->init,m->map,m->map_bytes,true,&a->pins,&a->data))return false;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    uint32_t blank[3];
    if(ln_n58_wal_mount_blank_units(m,blank)&&
       a->policy.units<=owner.units&&a->data.overlay.units==owner.units-a->policy.units){
        owner.tracked_metadata=a->policy.units;
        /* The ordinary mask restarts at a warm checkpoint. The census mask
         * spans all checkpoints on this retained physical writer. */
        for(unsigned i=0;i<3u;i++){
            owner.modified[i]=owner.census_modified[i]=0;
            owner.unmodified[i]=owner.census_unmodified[i]=UINT32_MAX;
        }
        /* A metadata unit qualifies only if its entire previous census was FF.
         * Its first attempted mutation excludes it even if the command fails. */
        for(unsigned i=0;i<a->policy.units;i++)if(!(blank[i/32u]&(1u<<(i%32u))))note_mutation(i);
    }
#endif
    return true;
}
static bool merge_separate(const struct ln_n58_recovery_source *s,const struct ln_n58_wal_writer *w,
    const struct ln_n58_wal_mount *m,const struct ln_n58_wal_merge_copy *copy){
    if(!span(copy,sizeof(*copy))||((uintptr_t)copy&3u)||copy->started||
       !span(m,sizeof(*m))||!span(m->work,sizeof(*m->work))||
       !separate(copy,sizeof(*copy),&owner,sizeof(owner))||
       !separate(copy,sizeof(*copy),s,sizeof(*s))||!separate(copy,sizeof(*copy),w,sizeof(*w))||
       !separate(copy,sizeof(*copy),m,sizeof(*m))||!separate(copy,sizeof(*copy),m->work,sizeof(*m->work))||
       !separate(copy,sizeof(*copy),m->root,sizeof(*m->root))||
       !separate(copy,sizeof(*copy),m->init,4096)||!separate(copy,sizeof(*copy),m->map,m->map_bytes))return false;
    return true;
}
bool ln_n58_volume_raw_merge_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_wal_mount *m,struct ln_n58_wal_merge_copy *copy){
    if(!merge_separate(s,w,m,copy)||!ln_n58_volume_raw_writer_bind_mount(s,w,m))return false;
    owner.merge=copy;owner.merge_data=&m->work->data;return true;
}
static enum ln_n58_recovery_read_result rebuild_current(void *context){
    if(context!=(void *)(uintptr_t)owner.epoch||!owner.active||!owner.source||!owner.writer||!owner.rebuild)
        return LN_N58_RECOVERY_READ_UNCERTAIN;
    const struct ln_n58_root_rebuild *r=owner.rebuild;
    if(owner.closed&&(!owner.closed_work||r->work!=owner.closed_work||r->closed!=owner.closed)){
        owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
    }
    const struct ln_n58_recovery_root_scan *h=owner.head;
    struct ln_n58_wal_writer *w=owner.writer;struct ln_n58_recovery_source *s=owner.source;
    if(owner.unsafe||w->source!=s||!w->active||!w->frozen||w->unsafe_latched||
       w->consumed_epoch!=owner.epoch||w->program!=rebuild_program||w->erase!=rebuild_erase||w->idle!=rebuild_idle||
       s->epoch!=owner.epoch||s->read!=read||s->context!=context||!s->active||s->unsafe_latched||
       !ln_n58_nand_dma_idle())return uncertain();
    if(owner.write_failed)return LN_N58_RECOVERY_READ_FAILED;
    unsigned mask=h->latest.state.victim<3u?7u&~(1u<<h->latest.state.victim):0;
    uint8_t sha[32];
    bool valid=r->started&&r->active&&!r->complete&&!r->error&&!r->canceled&&!r->unsafe_latched&&
        r->writer==w&&(owner.closed?(r->closed==owner.closed&&owner.closed->source==s&&
            &owner.closed->region->scan==h):(!r->closed&&r->mount->source==s&&r->mount->root==h))&&r->epoch==owner.epoch&&
        r->victim==h->latest.state.victim&&r->ce==h->latest.state.anchor_bank[r->victim]&&r->ce>=1u&&r->ce<=3u&&
        r->physical_bytes==owner.bytes&&h->complete&&!h->active&&!h->error&&!h->unsafe_latched&&
        h->epoch==owner.epoch&&!h->unreadable_mask&&mask&&
        (h->latest_mask&mask)==mask&&(h->latest_pristine_mask&mask)==mask&&
        (owner.closed?(h->latest.native_ownership==LN_N58_RECOVERY_NATIVE_CLOSED&&!h->latest.state.flags):
            (h->latest.native_ownership==LN_N58_RECOVERY_NATIVE_ACTIVE&&h->latest.state.flags==LN_N58_JOURNAL_ROOT_OPEN))&&
        h->latest.state.phase==LN_N58_JOURNAL_ROOT_INTENT&&equal(h->latest_digest,owner.root_sha256,32);
    hash(&h->latest,sizeof(h->latest),sha);valid=valid&&equal(sha,owner.root_fields_sha256,32);
    if(owner.closed)valid=valid&&ln_n58_closed_root_current(owner.closed,mask,1u|(mask<<1),&r->work->closed_proof);
    else{
        hash(owner.init,4096,sha);valid=valid&&equal(sha,owner.init_sha256,32);
        hash(owner.map,owner.map_bytes,sha);valid=valid&&equal(sha,owner.map_sha256,32);
    }
    if(!valid){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    return LN_N58_RECOVERY_READ_IDLE;
}
static enum ln_n58_recovery_read_result rebuild_program(void *context,unsigned ce,uint32_t row,const uint8_t *raw,unsigned bytes){
    enum ln_n58_recovery_read_result result=rebuild_current(context);if(result!=LN_N58_RECOVERY_READ_IDLE)return result;
    const struct ln_n58_root_rebuild *r=owner.rebuild;uint8_t sha[32];
    if(r->phase!=LN_N58_ROOT_REBUILD_PROGRAM||ce!=r->ce||row!=r->row||row>=r->total_rows||row>=128u||
       bytes!=owner.bytes||raw!=r->work->encoded){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    hash(raw,bytes,sha);if(!equal(sha,r->encoded_sha256,32)){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    return write_result(ln_n58_volume_raw_rebuild_program(&owner,ce,row,bytes,raw));
}
static enum ln_n58_recovery_read_result rebuild_erase(void *context,unsigned ce,unsigned block){
    enum ln_n58_recovery_read_result result=rebuild_current(context);if(result!=LN_N58_RECOVERY_READ_IDLE)return result;
    const struct ln_n58_root_rebuild *r=owner.rebuild;
    if(r->phase!=LN_N58_ROOT_REBUILD_ERASE||ce!=r->ce||block||r->row){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    return write_result(ln_n58_volume_raw_rebuild_erase(&owner,ce,owner.bytes));
}
static enum ln_n58_recovery_read_result rebuild_idle(void *context){
    enum ln_n58_recovery_read_result result=rebuild_current(context);if(result!=LN_N58_RECOVERY_READ_IDLE)return result;
    if(owner.rebuild->phase!=LN_N58_ROOT_REBUILD_IDLE){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    return result;
}
bool ln_n58_volume_raw_root_rebuild_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    struct ln_n58_wal_mount *m,struct ln_n58_root_rebuild *r){
    const void *p[]={s,w,m,r};const unsigned n[]={sizeof(*s),sizeof(*w),sizeof(*m),sizeof(*r)};
    for(unsigned a=0;a<4;a++){
        if(((uintptr_t)p[a]&3u)||!separate(p[a],n[a],&owner,sizeof(owner)))return false;
        for(unsigned b=0;b<a;b++)if(!separate(p[a],n[a],p[b],n[b]))return false;
    }
    if(!span(m->root,sizeof(*m->root))||!span(m->work,sizeof(*m->work))||r->started||m->source!=s||
       owner.source!=s||!owner.active||owner.unsafe||owner.writer||activation.active||native_gc.active||rebind_owner||owner.write_failed||
       owner.write_epoch>=owner.epoch||s->epoch!=owner.epoch||s->read!=read||s->context!=(void *)(uintptr_t)owner.epoch||
       s->active||s->unsafe_latched||w->source!=s||!w->frozen||w->active||w->unsafe_latched||
       w->consumed_epoch>=owner.epoch||w->program||w->erase||w->idle||
       !ln_n58_wal_mount_root_gc_recovery(m,owner.epoch)||!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_recovery_root_scan *h=m->root;
    unsigned victim=h->latest.state.victim,mask=7u&~(1u<<victim);
    if((h->latest_mask&mask)!=mask||(h->latest_pristine_mask&mask)!=mask||
       h->latest.state.physical_blocks!=owner.blocks||h->latest.state.physical_bytes!=owner.bytes)return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned j=0;j<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);j++)
        if(ln_n58_nand_profiles[j].id==ln_read_le32(owner.ids+4)){
            if(profile)return false;profile=ln_n58_nand_profiles+j;
        }
    if(!profile||!profile->backup_candidate)return false;
    for(unsigned ce=0;ce<4;ce++)if(!equal(owner.ids+16u*ce+4,h->latest.state.chip_id[ce],12))return false;
    const void *inputs[]={m->root,m->work,m->init,m->map};
    const unsigned sizes[]={sizeof(*m->root),sizeof(*m->work),4096,m->map_bytes};
    for(unsigned a=0;a<4;a++)for(unsigned b=0;b<4;b++)
        if(!separate(p[a],n[a],inputs[b],sizes[b]))return false;
    if(owner.pins.complete){if(!pins_equal(&owner.pins,&m->work->pins))return false;}
    else owner.pins=m->work->pins;
    owner.head=h;owner.init=m->init;owner.map=m->map;owner.map_bytes=m->map_bytes;
    hash(&h->latest,sizeof(h->latest),owner.root_fields_sha256);
    for(unsigned j=0;j<32;j++){
        owner.root_sha256[j]=h->latest_digest[j];owner.init_sha256[j]=h->latest.state.context_sha256[j];
        owner.map_sha256[j]=h->latest.map.sha256[j];
    }
    owner.merge=0;owner.merge_data=0;owner.rebuild=r;owner.closed_work=0;owner.units=0;
    owner.write_epoch=owner.epoch;owner.writer=w;w->program=rebuild_program;w->erase=rebuild_erase;w->idle=rebuild_idle;
    return true;
}
bool ln_n58_volume_raw_closed_rebuild_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_closed_root_authority *a,struct ln_n58_root_rebuild *r,struct ln_n58_root_rebuild_work *work){
#ifdef STOCK_CONTROLLER_WRITER
    if(drain_controller||drain_save)return false;
#endif
    const void *p[]={s,w,a,r};const unsigned n[]={sizeof(*s),sizeof(*w),sizeof(*a),sizeof(*r)};
    for(unsigned j=0;j<4;j++){
        if(((uintptr_t)p[j]&3u)||!separate(p[j],n[j],&owner,sizeof(owner)))return false;
        for(unsigned k=0;k<j;k++)if(!separate(p[j],n[j],p[k],n[k]))return false;
    }
    if(!span(a->region,sizeof(*a->region))||!span(a->installation,sizeof(*a->installation))||
       !span(work,sizeof(*work))||((uintptr_t)work&31u)||r->started||a->source!=s||
       owner.source!=s||!owner.active||owner.unsafe||owner.writer||activation.active||native_gc.active||
       rebind_owner||owner.write_failed||owner.write_epoch>=owner.epoch||a->epoch!=owner.epoch||
       s->epoch!=owner.epoch||s->read!=read||s->context!=(void *)(uintptr_t)owner.epoch||
       s->active||s->unsafe_latched||w->source!=s||!w->frozen||w->active||w->unsafe_latched||
       w->consumed_epoch>=owner.epoch||w->program||w->erase||w->idle||!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_recovery_root_scan *h=&a->region->scan;
    unsigned victim=h->latest.state.victim;
    if(victim>=3u||h->latest.state.phase!=LN_N58_JOURNAL_ROOT_INTENT)return false;
    unsigned mask=7u&~(1u<<victim);
    for(unsigned j=0;j<4;j++)if(!separate(work,sizeof(*work),p[j],n[j]))return false;
    if(!separate(work,sizeof(*work),&owner,sizeof(owner))||
       !separate(work,sizeof(*work),&native_gc,sizeof(native_gc))||
       !separate(work,sizeof(*work),&activation,sizeof(activation))||
       !separate(work,sizeof(*work),a->region,sizeof(*a->region))||
       !separate(work,sizeof(*work),a->installation,sizeof(*a->installation))||
       !ln_n58_closed_root_current(a,mask,1u|(mask<<1),&work->closed_proof)||
       h->latest.state.physical_blocks!=owner.blocks||h->latest.state.physical_bytes!=owner.bytes)return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned j=0;j<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);j++)
        if(ln_n58_nand_profiles[j].id==ln_read_le32(owner.ids+4)){
            if(profile)return false;profile=ln_n58_nand_profiles+j;
        }
    if(!profile||!profile->backup_candidate)return false;
    for(unsigned ce=0;ce<4;ce++)if(!equal(owner.ids+16u*ce+4,h->latest.state.chip_id[ce],12))return false;
    for(unsigned j=0;j<4;j++)if(!separate(p[j],n[j],a->region,sizeof(*a->region))||
        !separate(p[j],n[j],a->installation,sizeof(*a->installation)))return false;
    if(!separate(a->region,sizeof(*a->region),&owner,sizeof(owner))||
       !separate(a->installation,sizeof(*a->installation),&owner,sizeof(owner)))return false;
    owner.head=h;owner.init=owner.map=0;owner.map_bytes=0;owner.closed=a;
    hash(&h->latest,sizeof(h->latest),owner.root_fields_sha256);
    for(unsigned j=0;j<32;j++)owner.root_sha256[j]=h->latest_digest[j];
    owner.merge=0;owner.merge_data=0;owner.rebuild=r;owner.closed_work=work;owner.units=0;
    owner.write_epoch=owner.epoch;owner.writer=w;w->program=rebuild_program;w->erase=rebuild_erase;w->idle=rebuild_idle;
    return true;
}
bool ln_n58_volume_raw_writer_unbind(struct ln_n58_wal_writer *w){
    if(!span(w,sizeof(*w))||((uintptr_t)w&3u)||owner.writer!=w||!owner.active||owner.unsafe||!owner.source||
       w->source!=owner.source||w->active||w->unsafe_latched||owner.source->active||owner.source->unsafe_latched||
       (owner.rebuild?(w->program!=rebuild_program||w->erase!=rebuild_erase||w->idle!=rebuild_idle):
        (w->program!=write_program||w->erase!=write_erase||w->idle!=write_idle)))return false;
    if(!ln_n58_nand_dma_idle()){(void)uncertain();return false;}
    w->program=0;w->erase=0;w->idle=0;w->source=0;w->frozen=false;owner.writer=0;owner.merge=0;owner.merge_data=0;owner.rebuild=0;owner.closed=0;owner.closed_work=0;
    return true;
}
static bool writer_renew(struct ln_n58_wal_io *io,const struct ln_n58_wal_reclaim *metadata,
    const struct ln_n58_wal_reclaim *data,struct ln_n58_wal_merge_copy *copy,const struct ln_n58_wal_baseline *folded,const uint32_t rechecked[3]){
    if(!io||!io->opened||!io->mount||!io->live||!owner.writer||!owner.source||
       !owner.active||owner.unsafe||owner.write_failed||owner.merge||owner.rebuild||activation.active||native_gc.active||rebind_owner||
       owner.epoch>=UINT32_MAX-1u||owner.close_epoch==owner.epoch||owner.write_epoch!=owner.epoch||
       io->epoch!=owner.epoch||io->live->writer!=owner.writer||io->mount->source!=owner.source||
       io->mount->root!=owner.head||io->mount->init!=owner.init||io->mount->map!=owner.map||
       io->mount->map_bytes!=owner.map_bytes||owner.head->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_ACTIVE||
       owner.writer->source!=owner.source||owner.writer->active||owner.writer->unsafe_latched||!owner.writer->frozen||
       owner.writer->consumed_epoch!=owner.epoch||owner.writer->program!=write_program||
       owner.writer->idle!=write_idle||owner.writer->erase!=write_erase||owner.source->read!=read||
       owner.source->active||owner.source->unsafe_latched||owner.source->epoch!=owner.epoch||
       owner.source->context!=(void *)(uintptr_t)owner.epoch||!material_current()||
       !pins_equal(&owner.pins,&io->mount->work->pins))return false;
    if(!ln_n58_nand_dma_idle()){(void)uncertain();return false;}
    /* The raw owner alone mints a callback cookie. No chip reset, mapper
     * release or grant to another owner intervenes. A failed CPU handoff can
     * leave partially copied inventories; fence further controller mutation. */
    uint32_t next=owner.epoch+1u;
#ifdef LN_N58_OS_PUBLICATION_SOURCE
    if(folded){
        uint32_t blank[3],changed[3];
        bool reclaimed=!copy&&io->live->data_reclamation_started;
        if(!ln_n58_volume_raw_recheck_units(io->mount,0,true,blank,changed))return false;
        if(owner.writer->data_readback_corrected){
            const struct ln_n58_wal_writer *w=owner.writer;
            if(!copy||!rechecked||!(w->readback_units[0]|w->readback_units[1]|w->readback_units[2]))return false;
            for(unsigned j=0;j<3u;j++)if(w->readback_units[j]!=~w->readback_inverse[j]||
                (w->readback_units[j]&~changed[j])||(w->readback_units[j]&~rechecked[j]))return false;
        }
        if(copy){
            if(!merge_separate(owner.source,owner.writer,io->mount,copy)||
               (!io->have_head&&(changed[0]|changed[1]|changed[2])))return false;
        }else if(!io->live->adopted_merge||io->have_head||io->live->reclaim_corrected_members||
            (reclaimed?(!ln_n58_volume_raw_reclaim_matches(data)||!equal(changed,data->victims,sizeof(changed))):
                        (changed[0]|changed[1]|changed[2])))return false;
        if(!copy){
            if(!ln_n58_wal_io_group_settle(io,metadata,data,folded))return false;
            /* The same ordinary writer remains bound. Its full verified DATA
             * erase set is now incorporated in this exact merged inventory. */
            for(unsigned n=owner.tracked_metadata;n<owner.units;n++){
                uint32_t bit=1u<<(n%32u);
                owner.modified[n/32u]&=~bit;owner.unmodified[n/32u]|=bit;
                owner.census_modified[n/32u]&=~bit;owner.census_unmodified[n/32u]|=bit;
            }
            owner.reclaim_epoch=0;return true;
        }
        if(!ln_n58_wal_io_group_checkpoint(io,metadata,data,next,folded,false)){
            /* The pure checkpoint may have reused mount scratch. Retire it
             * before falling back to independent physical discovery. */
            owner.write_failed=true;owner.tracked_metadata=0;io->opened=false;return false;
        }
        owner.merge=copy;owner.merge_data=copy?&io->mount->work->data:0;
        if(copy&&owner.writer->data_readback_corrected){
            /* The new group owns these verified units through publication and
             * rechecks them again under the new BASE before ordinary writes. */
            owner.writer->data_readback_corrected=false;
            __builtin_memset(owner.writer->readback_units,0,sizeof(owner.writer->readback_units));
            __builtin_memset(owner.writer->readback_inverse,0,sizeof(owner.writer->readback_inverse));
        }
        io->opened=io->read_valid=false;
    }else
#else
    (void)copy;(void)folded;(void)rechecked;
#endif
    if(!ln_n58_wal_io_checkpoint(io,metadata,data,next)){owner.write_failed=true;io->fenced=true;return false;}
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    /* The validated checkpoint has adopted every completed foreground DATA
     * write. Metadata blank evidence still dates to the original census. */
    if(owner.tracked_metadata&&owner.tracked_metadata<=owner.units&&owner.units<=LN_N58_CONTEXT_INIT_UNITS){
        for(unsigned i=0;i<3u;i++)if(owner.modified[i]!=~owner.unmodified[i])owner.tracked_metadata=0;
        if(owner.tracked_metadata)for(unsigned i=owner.tracked_metadata;i<owner.units;i++){
            uint32_t bit=1u<<(i%32u);
            owner.modified[i/32u]&=~bit;owner.unmodified[i/32u]|=bit;
        }
    }
#endif
    owner.epoch=owner.write_epoch=owner.source->epoch=next;
    owner.source->context=(void *)(uintptr_t)next;
    return true;
}
bool ln_n58_volume_raw_writer_renew(struct ln_n58_wal_io *io,const struct ln_n58_wal_reclaim *metadata,
    const struct ln_n58_wal_reclaim *data){
    return writer_renew(io,metadata,data,0,0,0);
}
#ifdef LN_N58_OS_PUBLICATION_SOURCE
bool ln_n58_volume_raw_group_normalize(struct ln_n58_wal_io *io,const struct ln_n58_wal_reclaim *metadata,
    const struct ln_n58_wal_reclaim *data,const struct ln_n58_wal_baseline *folded){
    return folded&&writer_renew(io,metadata,data,0,folded,0);
}
bool ln_n58_volume_raw_group_renew(struct ln_n58_wal_io *io,const struct ln_n58_wal_reclaim *metadata,
    const struct ln_n58_wal_reclaim *data,struct ln_n58_wal_merge_copy *copy,const struct ln_n58_wal_baseline *folded,const uint32_t rechecked[3]){
    return copy&&folded&&writer_renew(io,metadata,data,copy,folded,rechecked);
}
#endif
bool ln_n58_volume_raw_initial_close_prepare(struct ln_n58_wal_writer *w,uint8_t *canonical){
    if(!span(w,sizeof(*w))||owner.writer!=w||!owner.head||!owner.active||owner.unsafe||
       owner.close_epoch||owner.head->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL||
       owner.head->latest.state.generation>=UINT64_MAX-1u||w->active||w->unsafe_latched||!w->frozen||
       w->source!=owner.source||owner.source->active||owner.source->unsafe_latched||
       w->consumed_epoch>=owner.epoch||!ln_n58_nand_dma_idle()||!material_current()||
       !separate(canonical,4096,&owner,sizeof(owner))||!separate(canonical,4096,w,sizeof(*w))||
       !separate(canonical,4096,owner.source,sizeof(*owner.source))||
       !separate(canonical,4096,owner.head,sizeof(*owner.head))||
       !separate(canonical,4096,owner.init,4096)||!separate(canonical,4096,owner.map,owner.map_bytes))return false;
    for(unsigned n=0;n<3;n++)if(owner.head->free_pages[n]<2u||owner.head->high_water[n]>owner.head->capacity||
        owner.head->free_pages[n]!=owner.head->capacity-owner.head->high_water[n])return false;
    if(!ln_n58_context_prepare_close(&owner.head->latest,owner.root_sha256,owner.init,&owner.closing)||
       !ln_n58_recovery_root_encode(&owner.closing,owner.wire,owner.projection)||
       !ln_n58_volume_initial_close_claim(owner.epoch,&owner.head->latest.state,owner.init))return false;
    owner.close_epoch=owner.epoch;owner.close_attempted=0;
    for(unsigned n=0;n<4096;n++)canonical[n]=owner.wire[n];
    w->consumed_epoch=owner.epoch;w->active=true;owner.source->active=true;return true;
}
enum ln_n58_recovery_read_result ln_n58_volume_raw_initial_close_member(struct ln_n58_wal_writer *w,unsigned member){
    if(!span(w,sizeof(*w))||owner.writer!=w||owner.close_epoch!=owner.epoch||member>=3u)
        return LN_N58_RECOVERY_READ_FAILED;
    enum ln_n58_recovery_read_result state=write_current((void *)(uintptr_t)owner.epoch);
    if(state!=LN_N58_RECOVERY_READ_IDLE)return state;
    if(owner.close_attempted&(1u<<member)){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    if(!ln_n58_recovery_root_encode(&owner.closing,owner.wire,owner.projection)||
       !ln_n58_recovery_root_frame_encode(owner.wire,member,owner.close_frame,owner.projection)||
       !ln_n58_boot_page_encode(owner.close_frame,owner.close_raw,owner.bytes)){
        owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;
    }
    unsigned ce=owner.head->latest.state.anchor_bank[member];
    unsigned page=(owner.head->latest.state.apple_bytes+1535u)/1536u+owner.head->high_water[member];
    if(ce<1u||ce>3u||page>=128u){owner.write_failed=true;return LN_N58_RECOVERY_READ_FAILED;}
    owner.close_attempted|=1u<<member;
    return write_result(ln_n58_volume_raw_close_program(&owner,ce,page,owner.bytes,owner.close_raw));
}
#include "raw_activate.inc"
#include "raw_root_gc.inc"
#include "raw_rebind.inc"
#ifdef STOCK_CONTROLLER_WRITER
#include "raw_drain_controller.inc"
#include "raw_drain_save.inc"
#endif
#endif
#else
bool ln_n58_volume_raw_source_open(struct ln_n58_recovery_source *s,const struct ln_n58_journal_root *r,uint32_t epoch){
    (void)s;(void)r;(void)epoch;return false;
}
bool ln_n58_volume_raw_source_close(struct ln_n58_recovery_source *s){(void)s;return false;}
#endif
#ifndef STOCK_CONTROLLER_WRITER
bool ln_n58_volume_raw_drain_controller_begin(struct ln_n58_recovery_source *s,
    struct ln_n58_drain_controller_work *w){(void)s;(void)w;return false;}
bool ln_n58_volume_raw_drain_controller_poll(struct ln_n58_drain_controller_work *w,
    uint32_t now,bool *finished){(void)w;(void)now;(void)finished;return false;}
#endif
#ifndef RAW_WRITER_ENABLED
bool ln_n58_volume_raw_rebind_begin(const struct ln_n58_relocate_map *c,struct ln_n58_native_rebind *r){(void)c;(void)r;return false;}
bool ln_n58_volume_raw_rebind_poll(struct ln_n58_native_rebind *r){(void)r;return false;}
bool ln_n58_volume_raw_rebind_complete(const struct ln_n58_native_rebind *r){(void)r;return false;}
bool ln_n58_volume_raw_writer_renew(struct ln_n58_wal_io *io,const struct ln_n58_wal_reclaim *m,
    const struct ln_n58_wal_reclaim *d){(void)io;(void)m;(void)d;return false;}
bool ln_n58_volume_raw_root_gc_begin(struct ln_n58_wal_mount *m,const struct ln_n58_recovery_installation *i,
    const struct ln_n58_recovery_region *r,const struct ln_n58_recovery_scan *maps,
    const struct ln_n58_context_scan *c,unsigned operation){(void)m;(void)i;(void)r;(void)maps;(void)c;(void)operation;return false;}
bool ln_n58_volume_raw_root_gc_poll(struct ln_n58_wal_mount *m){(void)m;return false;}
bool ln_n58_volume_raw_root_gc_complete(struct ln_n58_wal_mount *m,uint8_t sha[32]){(void)m;(void)sha;return false;}
bool ln_n58_volume_raw_closed_gc_begin(const struct ln_n58_closed_root_authority *a,unsigned op){(void)a;(void)op;return false;}
bool ln_n58_volume_raw_closed_gc_poll(const struct ln_n58_closed_root_authority *a){(void)a;return false;}
bool ln_n58_volume_raw_closed_gc_complete(const struct ln_n58_closed_root_authority *a,uint8_t sha[32]){(void)a;(void)sha;return false;}
bool ln_n58_volume_raw_root_rebuild_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    struct ln_n58_wal_mount *m,struct ln_n58_root_rebuild *r){(void)s;(void)w;(void)m;(void)r;return false;}
bool ln_n58_volume_raw_closed_rebuild_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_closed_root_authority *a,struct ln_n58_root_rebuild *r,struct ln_n58_root_rebuild_work *v){
    (void)s;(void)w;(void)a;(void)r;(void)v;return false;}
bool ln_n58_volume_raw_activate_begin(struct ln_n58_wal_mount *m){(void)m;return false;}
bool ln_n58_volume_raw_activate_poll(struct ln_n58_wal_mount *m){(void)m;return false;}
bool ln_n58_volume_raw_activate_complete(struct ln_n58_wal_mount *m){(void)m;return false;}
bool ln_n58_volume_raw_update_begin(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *u){(void)m;(void)u;return false;}
bool ln_n58_volume_raw_update_poll(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *u){(void)m;(void)u;return false;}
bool ln_n58_volume_raw_update_complete(struct ln_n58_wal_mount *m,struct ln_n58_wal_update *u){(void)m;(void)u;return false;}
bool ln_n58_volume_raw_boot_reset_begin(struct ln_n58_wal_mount *m){(void)m;return false;}
bool ln_n58_volume_raw_boot_reset_poll(struct ln_n58_wal_mount *m){(void)m;return false;}
bool ln_n58_volume_raw_boot_reset_complete(struct ln_n58_wal_mount *m,uint8_t digest[32]){(void)m;(void)digest;return false;}
bool ln_n58_volume_raw_boot_attempt_begin(struct ln_n58_wal_mount *m,struct ln_n58_wal_boot *b){(void)m;(void)b;return false;}
bool ln_n58_volume_raw_boot_attempt_poll(struct ln_n58_wal_mount *m,struct ln_n58_wal_boot *b){(void)m;(void)b;return false;}
bool ln_n58_volume_raw_boot_attempt_complete(struct ln_n58_wal_mount *m,struct ln_n58_wal_boot *b,uint8_t digest[32]){(void)m;(void)b;(void)digest;return false;}
bool ln_n58_volume_raw_initial_close_prepare(struct ln_n58_wal_writer *w,uint8_t *canonical){(void)w;(void)canonical;return false;}
enum ln_n58_recovery_read_result ln_n58_volume_raw_initial_close_member(struct ln_n58_wal_writer *w,unsigned member){
    (void)w;(void)member;return LN_N58_RECOVERY_READ_FAILED;
}
bool ln_n58_volume_raw_writer_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_recovery_root_scan *h,const uint8_t *init,const uint8_t *map,unsigned bytes){
    (void)s;(void)w;(void)h;(void)init;(void)map;(void)bytes;return false;
}
bool ln_n58_volume_raw_writer_unbind(struct ln_n58_wal_writer *w){(void)w;return false;}
bool ln_n58_volume_raw_writer_bind_mount(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,const struct ln_n58_wal_mount *m){
    (void)s;(void)w;(void)m;return false;
}
bool ln_n58_volume_raw_merge_bind(struct ln_n58_recovery_source *s,struct ln_n58_wal_writer *w,
    const struct ln_n58_wal_mount *m,struct ln_n58_wal_merge_copy *c){
    (void)s;(void)w;(void)m;(void)c;return false;
}
#endif
