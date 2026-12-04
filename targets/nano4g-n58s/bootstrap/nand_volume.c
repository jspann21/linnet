/* Original bounded N58 one-way VSVFL/Whimory read-only reconstruction.
 * Separately gated maintenance and native-writer bridges require exclusive
 * ownership of its existing scratch; native media mutation also keeps the
 * legacy mapper OFF. Format evidence and qualification: ../storage.md.
 * Each mapper poll processes one physical page; mappings stay native-owned.
 */
#include <stdint.h>
#include <stdbool.h>
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
extern void ln_memory_copy(void *,const void *,uint32_t);
#endif
#include "bch.h"
#include "erased.h"
#include "media_page.h"
#include "volume_source.h"
#include "volume_evidence.h"
#include "volume_checkpoint.h"
#include "volume_raw_source.h"
#include "volume_initial.h"
#include "volume_boot.h"
#include "initial_quarantine.h"
#include "boot/include/sha256.h"
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
#include "volume_initial_relocation.h"
static struct ln_n58_relocation_work *relocation_reader;
#endif
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
#include "volume_initial_commission.h"
static bool commission_started,commission_mapper_begin;
static bool commission_output_separate(const void *,unsigned);
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_CANDIDATE
#include "linnet_boot_settings.h"
#endif
#if defined(LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE) || defined(LINNET_N58_CLOSED_REPAIR_CANDIDATE) || defined(LINNET_N58_INITIAL_COMMISSION_CANDIDATE)
#define N58_BOOT_PUBLICATION_CORE 1
#if (!defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) && !defined(LINNET_N58_ROOT_PREPARE_CANDIDATE) && !defined(LINNET_N58_CLOSED_REPAIR_CANDIDATE)) || !defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#error "Boot publication requires a separately admitted native owner and audits"
#endif
#include "boot_page.h"
#include "services/state/store.h"
static const void *boot_program_owner;
enum {BOOT_OWNER_NONE,BOOT_OWNER_SETTINGS,BOOT_OWNER_ROOT,BOOT_OWNER_REPAIR,BOOT_OWNER_OPEN,BOOT_OWNER_APPLE_RESTORE,BOOT_OWNER_COMMISSION};
static unsigned boot_program_role;
static uint32_t boot_program_epoch;
static unsigned boot_program_mask;
static bool boot_program_unsafe,boot_program_failed;
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
#include "recovery_root.h"
static uint32_t boot_root_page,boot_root_attempted;
static uint8_t boot_root_digest[32];
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE
static bool boot_program_interrupt;
extern _Noreturn void ln_platform_hardware_reset(void);
#endif
#endif
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
#include "recovery_root_scan.h"
#include "recovery_context.h"
static struct {
    struct ln_n58_recovery_root root;
    uint8_t canonical[4096],projection[4096],frame[1536],digest[32];
    uint32_t epoch,scan_epoch,attempted,verified,required,page[3];
    bool started,initial;
} closed_repair;
#if defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)
#define N58_APPLE_RESTORE_CORE 1
#include "native_apple_restore.h"
#include "hal/s5l8720/memory_layout.h"
static struct {
    struct ln_n58_apple_restore *controller;
    uint32_t epoch,erased;
    bool active,failed;
} apple_restore_binding;
#endif
#endif
#if defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#define N58_CAPTURE_AUDIT 1
#include "recovery_capture.h"
#include "recovery_pool.h"
#include "media_page.h"
static struct {
    const void *owner;
    const struct ln_n58_recovery_root_scan *head;
    const uint8_t *map,*init;
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    struct ln_n58_recovery_pool_work pool;
    struct ln_sha256 hash;
    uint8_t original_init[4096],root_sha256[32];
    uint32_t epoch,scan_epoch,next,copied;
    bool started,failed,complete;
} capture_audit;
#include "recovery_region.h"
#include "recovery_map_publish.h"
#include "recovery_context_publish.h"
#include "recovery_root_publish.h"
static struct {
    struct ln_n58_recovery_root desired;
    struct ln_n58_recovery_region region;
    struct ln_n58_recovery_scan maps;
    struct ln_n58_context_scan context;
    struct ln_n58_context_policy policy;
    struct ln_n58_recovery_map_publish map_writer;
    struct ln_n58_context_publish context_writer;
    struct ln_n58_recovery_root_publish root_writer;
    union {
        struct ln_n58_recovery_map_work map;
        struct ln_n58_context_publish_work context;
        struct ln_n58_recovery_root_publish_work root;
    } writer;
    _Alignas(32) uint8_t map[LN_N58_RECOVERY_MAP_MAX],init[4096],wire[4096],projection[4096];
    uint8_t scanned_map[LN_N58_RECOVERY_MAP_MAX],scanned_init[4096],raw[4352],frame[1536],fragment[1404];
    uint8_t claim[32],init_sha256[32],digest[32];
    uint32_t epoch,scan_epoch,phase,error,stage,next,sequence;
    bool started,complete;
} namespace_open;
#endif
#if (defined(LINNET_N58_RAW_SOURCE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)) || defined(LINNET_N58_BOOT_RAW_SOURCE_CANDIDATE)
#define VOLUME_RAW_SOURCE_ENABLED 1
#endif
#if defined(LINNET_N58_RAW_SOURCE_CANDIDATE) && defined(LINNET_N58_NAND_WRITE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#define VOLUME_RAW_WRITE_ENABLED 1
#include "nand_write.h"
static bool raw_write_failed;
#endif
#if defined(LINNET_N58_INITIAL_REPLAY_CANDIDATE) && defined(LINNET_N58_RAW_SOURCE_CANDIDATE) && defined(LINNET_N58_WAL_BASELINE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#define INITIAL_REPLAY 1
#include "native_wal_mount.h"
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
static bool quarantine_remap_group(uint32_t epoch,const struct ln_n58_initial_quarantine_target *target,
    unsigned required_phase);
#endif
static struct {
    uint8_t context[4096];
    struct ln_n58_context_policy policy;
    struct ln_n58_journal_root expected;
    const uint8_t *checkpoint;
    uint8_t checkpoint_sha256[32];
    uint8_t *reference_buffer;
    struct ln_sha256 reference_hash;
    uint32_t reference_next,reference_total,checkpoint_capacity;
    bool reference_failed,reference_complete;
    uint32_t epoch,next,checkpoint_bytes,raw_epoch,pool_epoch,close_epoch;
    bool mode,armed,complete,released,rollback_audit,strict_pool;
} initial;
#endif
#ifdef LINNET_N58_FTL_AUDIT
#include "ftl_control.h"
#include "ftl_recovery.h"
#include "factory_bbt.h"
#include "vfl_snapshot.h"
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
#include "free_audit.h"
#include "factory_audit.h"
#include "boot/include/sha256.h"
static struct ln_n58_free_audit free_audit;
static struct ln_n58_factory_audit factory_audit[4];
static unsigned factory_audit_ce;
#endif
#include "boot/include/linnet_boot.h"
static struct ln_n58_vfl_snapshot vfl_group,vfl_selected[4];
static uint32_t admission_epoch;
static struct ln_n58_ftl_control control;
static struct ln_n58_ftl_recovery recovery;
static unsigned recovery_log,recovery_page,recovery_live;
static uint32_t recovery_maximum;
static struct ln_n58_factory_bbt factory[4];
static struct factory_progress {uint32_t state,error,reads,block,page,empty,repeat;} factory_info[4];
static unsigned factory_ce,factory_floor;
/* Native OS resident BSS, outside the fixed mapper scratch reservation. The
 * linker accounts for these tables against the actual resident-image bound. */
static uint16_t control_map[8192];
static uint8_t control_occupied[8192];
static uint8_t control_context[4096];
#endif
#include "nand_policy.h"
#define MAX_BLOCKS 8192u
#define MAX_LOGS 18u
#define MAX_PAGES 512u
extern void ln_n58_nand_identify(uint8_t out[64]);
extern uint32_t ln_n58_nand_raw_window(unsigned,unsigned,uint8_t *);
extern bool ln_n58_nand_dma_idle(void);
enum {OFF,SEED,RINGS,ENDPOINTS,LOGS,READY,FAILED,CONTROLS,REFERENCES,RECONCILE,FACTORY,FREE_AUDIT,FACTORY_AUDIT,INITIAL_AUDIT};
struct log_block {uint16_t block,logical,offset[MAX_PAGES];uint32_t sequence[MAX_PAGES];};
static struct {
    uint16_t base[MAX_BLOCKS];uint32_t sequence[MAX_BLOCKS];
    struct log_block logs[MAX_LOGS];
    uint8_t contexts[4][2048],group[2048];
    uint8_t raw[4352] __attribute__((aligned(32)));
    uint8_t data[4096] __attribute__((aligned(32)));
    /* Context probing ends before READY; its immutable raw copy then becomes
     * the logical read cache. Neither owner can run while the other is live. */
    union {
        uint8_t original[4352];
        uint8_t cache[4096];
    } scratch __attribute__((aligned(32)));
} volume __attribute__((section(".dram.volume"),aligned(32)));
static unsigned phase,error,banks,bankshift,sbshift,sbpages,blocks,spare,usable;
static unsigned bank,physical_block,group_start,replica,valid,ring_slot,endpoint,head,log_index,log_page,nlogs;
static uint16_t rings[4];
static uint32_t seen_counts[64];
static unsigned parity[4],group_parity,best_count,min_count,max_count,seq_min,seq_max;
static uint32_t last_hardware,corrected_bits,decoded_bits,cache_page,cache_sequence,cache_order;
static uint32_t provenance_epoch,cache_row;
static unsigned cache_ce;
static bool have_best,cache_valid,have_sequence,tail_failed,context_nonempty,group_suspect;
static uint32_t read_mismatch[14];
void ln_n58_volume_read_diagnostics(uint32_t out[14]){
    for(unsigned n=0;n<14u;n++)out[n]=read_mismatch[n];
}
#ifdef VOLUME_RAW_SOURCE_ENABLED
static const void *raw_source_owner;
static bool raw_source_unsafe;
#endif
static uint16_t get16(const uint8_t *p){return (uint16_t)(p[0]|((uint16_t)p[1]<<8));}
static uint32_t get32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void put32(uint8_t *p,uint32_t value){for(unsigned n=0;n<4;n++)p[n]=(uint8_t)(value>>(8*n));}
static void copy(uint8_t *out,const uint8_t *in,unsigned bytes){for(unsigned n=0;n<bytes;n++)out[n]=in[n];}
static bool same(const uint8_t *a,const uint8_t *b,unsigned bytes){for(unsigned n=0;n<bytes;n++)if(a[n]!=b[n])return false;return true;}
static bool erased(const uint8_t *p,unsigned bytes){return ln_n58_erased_bytes(p,bytes);}
static void fail(unsigned reason){error=reason;phase=FAILED;cache_valid=false;}
bool ln_n58_volume_busy(void){return (phase>=SEED&&phase<=LOGS)||phase==CONTROLS||phase==REFERENCES||phase==RECONCILE||phase==FACTORY||phase==FREE_AUDIT||phase==FACTORY_AUDIT||phase==INITIAL_AUDIT;}
uint32_t ln_n58_volume_pages(void){return phase==READY?(usable-23)<<sbshift:0;}
static bool sequence(uint32_t value){
    if(!have_sequence){seq_min=seq_max=value;have_sequence=true;return true;}
    if(value<seq_min)seq_min=value;if(value>seq_max)seq_max=value;
    return seq_max-seq_min<0x80000000u;
}
static bool decode(unsigned bytes,bool correct){
    int bits=ln_n58_media_page_decode(volume.raw,4096u+spare,bytes,correct,volume.data);
    if(bits<0)return false;
    decoded_bits=(unsigned)bits;return true;
}
/* -1: read/ECC failure; 0: erased; 1: decoded. No invented blank data. */
static int read(unsigned ce,unsigned row,unsigned bytes){
    last_hardware=ln_n58_nand_raw_window(ce,row,volume.raw);
    if(last_hardware!=1)return -1;
    if(erased(volume.raw,4096+spare))return 0;
    if(!decode(bytes,true))return -1;
    corrected_bits+=decoded_bits;return 1;
}
static bool context_sane(unsigned row){
    const uint8_t *p=volume.data;
    if(volume.raw[8]||volume.raw[9]!=0x80||get32(volume.raw)!=get32(p+4)||!get32(p)||!get32(p+4))return false;
    uint32_t sum=0xaabbccdd,xor=0xaabbccdd;
    for(unsigned n=0;n<0x7f8;n+=4){uint32_t word=get32(p+n);sum+=word;xor^=word;}
    if(sum!=get32(p+0x7f8)||xor!=get32(p+0x7fc)||get32(p+0x6da)!=0x10001)return false;
    unsigned count=get16(p+0x696),pool=get16(p+0x698),index=get16(p+0xc),used=get16(p+0xe);
    if(!count||count>pool||pool>=blocks||blocks-pool>820||index>=4||used<8||used>128||
       (used&7u)||used!=((row&127u)&~7u)+8u||get16(p+0x68e +2*index)!=(row>>7))return false;
    for(unsigned n=0;n<4;n++){
        unsigned block=get16(p+0x68e +2*n);
        if(!block||block>=blocks)return false;
        for(unsigned m=0;m<n;m++)if(get16(p+0x68e +2*m)==block)return false;
    }
    for(unsigned n=0;n<blocks-pool;n++){
        unsigned value=get16(p+0x26+2*n);
        if(value==0xfff0||value==0xffff)continue;
        if(value>=blocks)return false;
        for(unsigned m=0;m<n;m++)if(get16(p+0x26+2*m)==value)return false;
    }
    return true;
}
static bool context_possible(unsigned bytes){
    /* A valid context repeats its counter in metadata and payload. Both,
     * plus metadata type 00/80, are protected by the first BCH word. Each
     * differing bit needs at least one correction. Reject an impossible
     * framing before running its expensive Chien search; do not infer the
     * parity length from a NAND ID or skip either admissible format. */
    unsigned bits=0;
    for(unsigned n=0;n<6;n++){
        unsigned difference=n<4?volume.raw[n]^volume.raw[10+bytes+4+n]:
            volume.raw[n+4]^(n==5?0x80u:0u);
        while(difference){difference&=difference-1u;bits++;}
    }
    return bits<=(bytes==13?8u:16u);
}
static bool read_context(unsigned row){
    context_nonempty=true;
    last_hardware=ln_n58_nand_raw_window(bank,row,volume.scratch.original);
    if(last_hardware!=1)return false;
    if(erased(volume.scratch.original,4096+spare)){context_nonempty=false;return false;}
    unsigned matches=0,selected=0;
    for(unsigned bytes=13;bytes<=26;bytes+=13){
        if(10+8*(512+bytes)>4096+spare)continue;
        copy(volume.raw,volume.scratch.original,4352);
        if(!context_possible(bytes))continue;
        if(decode(bytes,true)&&context_sane(row)){matches++;selected=bytes;}
    }
    if(matches!=1)return false;
    copy(volume.raw,volume.scratch.original,4352);
    if(!decode(selected,true)||!context_sane(row))return false;
    corrected_bits+=decoded_bits;
    group_parity=selected;return true;
}
static bool resolve(unsigned ce,unsigned block,unsigned *physical){
    if(ce>=banks||block>=usable)return false;
    const uint8_t *p=volume.contexts[ce];unsigned pool=get16(p+0x698),slots=blocks-pool,result=block;
    for(unsigned n=0;n<slots;n++)if(get16(p+0x26+2*n)==block){result=pool+n;break;}
    for(unsigned n=0;n<slots;n++){
        unsigned value=get16(p+0x26+2*n);
        if(value==result||(value==0xffff&&pool+n==result))return false;
    }
    if(result>=blocks)return false;*physical=result;return true;
}
static int virtual_read(unsigned block,unsigned page){
    unsigned ce=page&(banks-1),physical;
    if(page>=sbpages||!resolve(ce,block,&physical))return -1;
    return read(ce,(physical<<7)+(page>>bankshift),parity[ce]);
}
#ifdef INITIAL_REPLAY
static unsigned initial_units(void){
    unsigned count=get32(initial.context+60);
    return count>=32u&&count<=LN_N58_CONTEXT_INIT_UNITS?count:0;
}
static bool initial_owned(unsigned ce,unsigned pb){
    if(!initial.mode)return false;
    for(unsigned n=0;n<initial_units();n++){
        const uint8_t *u=initial.context+512+8u*n;
        if(u[4]==ce&&get16(u)==pb)return true;
    }
    return false;
}
static bool initial_vfl(void){
    if(!initial.mode||banks!=4u||usable!=initial.policy.usable||
       !ln_n58_context_original_admission(&initial.policy,initial.context,initial.expected.context_sha256))return false;
    const uint8_t *e=initial.context+LN_N58_CONTEXT_ADMISSION_OFFSET;
    struct ln_sha256 h;uint8_t sha[32];
    for(unsigned ce=0;ce<4;ce++){
        if(parity[ce]!=e[72+ce]||!ln_n58_vfl_snapshot_valid(vfl_selected+ce)||
           !same(vfl_selected[ce].data,volume.contexts[ce],2048)||
           vfl_selected[ce].first_row!=get32(e+432+4u*ce))return false;
#ifdef LINNET_N58_DEVICE_VFL
        if(!ln_n58_vfl_media_layout(vfl_selected[ce].data,blocks,usable,0))return false;
#endif
        ln_sha256_init(&h);ln_sha256_update(&h,vfl_selected[ce].data,4096);
        ln_sha256_update(&h,vfl_selected[ce].metadata,10);
        uint8_t row[4];put32(row,vfl_selected[ce].first_row);ln_sha256_update(&h,row,4);ln_sha256_finish(&h,sha);
        if(!same(sha,e+176+32u*ce,32))return false;
    }
    return true;
}
#endif
static void start_group(void){
    replica=valid=0;group_parity=0;group_suspect=false;
#ifdef LINNET_N58_FTL_AUDIT
    ln_n58_vfl_snapshot_begin(&vfl_group,(physical_block<<7)+group_start);
#endif
}
static void start_bank(void){physical_block=1;group_start=0;have_best=false;min_count=0xffffffffu;max_count=0;start_group();}
void ln_n58_volume_begin(void){
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    if(relocation_reader)return;
#endif
#ifdef N58_BOOT_PUBLICATION_CORE
    bool retained_commission=false;
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
    retained_commission=commission_mapper_begin&&boot_program_role==BOOT_OWNER_COMMISSION&&boot_program_owner;
#endif
    if(boot_program_unsafe||(boot_program_owner&&!retained_commission))return;
    if(!retained_commission){
    boot_program_owner=0;boot_program_epoch=0;boot_program_mask=0;boot_program_role=BOOT_OWNER_NONE;
#ifdef LINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE
    boot_program_interrupt=false;
#endif
    }
#endif
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(raw_source_owner||raw_source_unsafe)return;
#endif
#ifdef INITIAL_REPLAY
    if(initial.mode&&!initial.armed)return;
    initial.armed=false;initial.complete=false;
#endif
    phase=OFF;error=corrected_bits=nlogs=endpoint=head=log_index=log_page=0;
    tail_failed=false;
    cache_valid=have_sequence=false;
    if(provenance_epoch==UINT32_MAX){fail(20);return;}
    provenance_epoch++;
#ifdef LINNET_N58_FTL_AUDIT
    if(admission_epoch==UINT32_MAX){fail(20);return;}
    admission_epoch++;
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
    free_audit=(struct ln_n58_free_audit){0};
    factory_audit_ce=0;
    for(unsigned n=0;n<4;n++)factory_audit[n]=(struct ln_n58_factory_audit){0};
#endif
    control=(struct ln_n58_ftl_control){0};
    recovery.phase=0;recovery.error=0;
    for(unsigned n=0;n<4;n++){
        ln_n58_vfl_snapshot_begin(&vfl_selected[n],0);
        factory[n]=(struct ln_n58_factory_bbt){0};factory_info[n]=(struct factory_progress){0};
    }
#endif
    uint8_t ids[64];ln_n58_nand_identify(ids);
    banks=0;bool gap=false;
    for(unsigned ce=0;ce<4;ce++){
        if(get32(ids+16*ce)){fail(1);return;}
        if(erased(ids+16*ce+4,12)){gap=true;continue;}
        if(gap||(ce&&!same(ids+4,ids+16*ce+4,12))){fail(2);return;}
        banks++;
    }
    if(banks!=2&&banks!=4){fail(2);return;}
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==get32(ids+4)){
            if(profile){fail(3);return;}profile=&ln_n58_nand_profiles[n];
        }
    if(!profile||profile->blocks>MAX_BLOCKS||(profile->spare!=128&&profile->spare!=218)){fail(3);return;}
    blocks=profile->blocks;spare=profile->spare;bankshift=banks==2?1:2;sbshift=7+bankshift;sbpages=1u<<sbshift;
#ifdef INITIAL_REPLAY
    if(initial.mode){
        if(banks!=4u||blocks!=initial.expected.physical_blocks||4096u+spare!=initial.expected.physical_bytes){fail(24);return;}
        for(unsigned ce=0;ce<4;ce++)if(!same(ids+16u*ce+4,initial.expected.chip_id[ce],12)){fail(24);return;}
        initial.epoch=provenance_epoch;
    }
#endif
    for(unsigned n=0;n<MAX_BLOCKS;n++){volume.base[n]=0xffff;volume.sequence[n]=0;}
    bank=0;start_bank();phase=SEED;
}
static void adopt(void){
    usable=get16(volume.contexts[0]+0x696);
    if(usable<=23||usable>MAX_BLOCKS){fail(9);return;}
    uint32_t low=get32(volume.contexts[0]),high=low;
    for(unsigned ce=0;ce<banks;ce++){
        if(get16(volume.contexts[ce]+0x696)!=usable){fail(9);return;}
        uint32_t value=get32(volume.contexts[ce]);if(value<low)low=value;if(value>high)high=value;
    }
    if(high-low>=0x80000000u){fail(10);return;}
#ifdef INITIAL_REPLAY
    if(initial.mode&&!initial_vfl()){fail(28);return;}
#endif
    /* Require the globally newest contexts to agree on the FTL triplet. */
    const uint8_t *newest=0;
    for(unsigned ce=0;ce<banks;ce++)if(get32(volume.contexts[ce])==high){
        if(newest&&!same(newest+0x69a,volume.contexts[ce]+0x69a,6)){fail(10);return;}
        newest=volume.contexts[ce];
    }
    for(unsigned n=0;n<3;n++){
        unsigned block=get16(newest+0x69a+2*n);
        if(!block||block>=usable){fail(10);return;}
        for(unsigned m=0;m<n;m++)if(get16(newest+0x69a+2*m)==block){fail(10);return;}
    }
    endpoint=head=0;
#ifdef LINNET_N58_FTL_AUDIT
    uint16_t selected[3];for(unsigned n=0;n<3;n++)selected[n]=get16(newest+0x69a+2*n);
    /* Keep the entire committed context in resident BSS. The fixed mapper
     * scratch contains only a 2048-byte VFL group and cannot retain this. */
    ln_n58_ftl_control_begin(&control,usable,sbpages,selected,control_context);
    /* Observe factory exclusions independently before admitting any future
     * writer. Search geometry comes from READID; no unit block address is
     * compiled into the image. This is still only a read-only audit. */
    factory_ce=0;factory_floor=blocks-blocks/10u;
    factory_info[0].block=blocks-1u;phase=FACTORY;
#else
    phase=ENDPOINTS;
#endif
}
#ifdef LINNET_N58_FTL_AUDIT
static void factory_next(unsigned reason){
    factory_info[factory_ce].state=reason?2u:1u;factory_info[factory_ce].error=reason;
    if(reason)factory[factory_ce]=(struct ln_n58_factory_bbt){0};
    if(++factory_ce>=banks){
        phase=CONTROLS;
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
        factory_audit_ce=0;phase=FACTORY_AUDIT;
#endif
        return;
    }
    factory_info[factory_ce].block=blocks-1u;
}
static void factory_step(void){
    struct factory_progress *p=&factory_info[factory_ce];
#ifdef INITIAL_REPLAY
    if(initial_owned(factory_ce,p->block)){
        if(p->page||p->repeat){fail(28);return;}
        if(p->block==factory_floor){factory_next(4);return;}
        p->block--;p->empty=0;return;
    }
#endif
    int status=read(factory_ce,p->block*128u+p->page,parity[factory_ce]);p->reads++;
    /* An unreadable possible newest record cannot silently select older
     * factory data. Refuse this audit; the separate reader may still mount. */
    if(status<0){factory_next(1);return;}
    if(p->repeat){
        struct ln_n58_factory_bbt again;
        if(status!=1||!ln_n58_factory_bbt_decode(volume.data,volume.raw,blocks,p->block,&again)){
            factory_next(3);return;
        }
        const uint8_t *a=(const uint8_t *)&again,*b=(const uint8_t *)&factory[factory_ce];
        for(unsigned n=0;n<sizeof again;n++)if(a[n]!=b[n]){factory_next(3);return;}
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
        if(!ln_n58_factory_audit_matches(&factory_audit[factory_ce],volume.data)){factory_next(3);return;}
#endif
        factory_next(0);return;
    }
    if(status==1){
        static const uint8_t marker[]={'D','E','V','I','C','E','I','N','F','O','B','B','T'};
        bool match=true;for(unsigned n=0;n<sizeof marker;n++)if(volume.data[n]!=marker[n])match=false;
        if(match){
            if(!ln_n58_factory_bbt_decode(volume.data,volume.raw,blocks,p->block,&factory[factory_ce])){
                factory_next(2);return;
            }
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
            if(!ln_n58_factory_audit_begin(&factory_audit[factory_ce],&factory[factory_ce],
                volume.data,volume.raw,p->block*128u+p->page,admission_epoch)){
                factory_next(5);return;
            }
#endif
            p->repeat=1;return;
        }
        p->empty=0;
    }else p->empty++;
    /* Apple's special-record region is the final ten percent. Three fully
     * erased pages end a candidate block; every actual read remains bounded.
     * Unknown framing/profile errors never enable writes or hide an older
     * audit failure behind an apparently successful read-only FAT mount. */
    if(++p->page>=128u||p->empty>=3u){
        if(p->block==factory_floor){factory_next(4);return;}
        p->block--;p->page=p->empty=0;
    }
}
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
static int factory_audit_read(unsigned ce,unsigned row){
    if(ce>=banks||row>=blocks*128u||(spare!=128u&&spare!=218u)||
       (parity[ce]!=13u&&parity[ce]!=26u)||10u+8u*(512u+parity[ce])>4096u+spare)return -1;
    last_hardware=ln_n58_nand_raw_window(ce,row,volume.raw);
    if(last_hardware!=1)return -1;
    if(erased(volume.raw,4096u+spare))return 0;
    unsigned bytes=parity[ce];
    /* Correct and verify the first complete codeword before classifying a
     * non-BBT page. Uncorrected metadata/signatures cannot skip coverage. */
    int bits=ln_n58_bch_correct(volume.raw+10u+bytes,volume.raw,10,volume.raw+10u,bytes);
    if(bits<0)return -1;
    corrected_bits+=(unsigned)bits;
    static const uint8_t prefix[]={'D','E','V','I','C','E','I','N','F','O'};
    bool possible=true;
    for(unsigned n=0;n<sizeof prefix;n++)if(volume.raw[10u+bytes+n]!=prefix[n])possible=false;
    if(volume.raw[9]==0x40u||volume.raw[9]==0x41u||!possible)return 2;
    if(!decode(bytes,true))return -1;
    corrected_bits+=decoded_bits;return 1;
}
static void factory_audit_step(void){
    if(factory_audit_ce>=banks){phase=CONTROLS;return;}
    struct ln_n58_factory_audit *s=&factory_audit[factory_audit_ce];
    uint32_t row;
    if(ln_n58_factory_audit_target(s,&row)){
#ifdef INITIAL_REPLAY
        if(initial_owned(factory_audit_ce,row/128u)){
            if(!ln_n58_factory_audit_initial_skip(s,row)){fail(28);return;}
        }else
#endif
        {
        int status=factory_audit_read(factory_audit_ce,row);
        ln_n58_factory_audit_page(s,row,status,volume.data,volume.raw);
        }
    }else if(s->phase==1u)ln_n58_factory_audit_page(s,0,-1,0,0);
    if(s->phase!=1u){
        /* Failure is retained separately; read-only mapping remains available.
         * No other chip is read through an uncertain DMA owner. */
        if(!ln_n58_nand_dma_idle()){fail(23);return;}
        if(++factory_audit_ce>=banks)phase=CONTROLS;
    }
}
#endif
#endif
static void group_done(void){
    if(phase==SEED){
        if(!valid){if(++physical_block>=200){fail(4);return;}start_group();return;}
        best_count=min_count=0xffffffffu;max_count=0;have_best=false;
        for(unsigned n=0;n<64;n++)seen_counts[n]=0;
        for(unsigned n=0;n<4;n++)rings[n]=get16(volume.group+0x68e +2*n);
        ring_slot=group_start=0;physical_block=rings[0];start_group();phase=RINGS;return;
    }
    if(!valid&&group_suspect){fail(4);return;}
    if(valid){
        uint32_t counter=get32(volume.group+4);
        unsigned group=(ring_slot<<4)+(group_start>>3);
        for(unsigned n=0;n<64;n++)if(n!=group&&seen_counts[n]==counter){fail(6);return;}
        seen_counts[group]=counter;
        if(counter<min_count)min_count=counter;if(counter>max_count)max_count=counter;
        if(max_count-min_count>=0x80000000u){fail(5);return;}
        if(have_best&&parity[bank]!=group_parity){fail(8);return;}
        if(have_best&&counter==best_count&&!same(volume.group,volume.contexts[bank],2048)){fail(6);return;}
        if(counter<best_count||!have_best){
            copy(volume.contexts[bank],volume.group,2048);parity[bank]=group_parity;best_count=counter;have_best=true;
#ifdef LINNET_N58_FTL_AUDIT
            ln_n58_vfl_snapshot_finish(&vfl_group);
            vfl_selected[bank]=vfl_group;
#endif
        }
    }
    group_start+=8;
    if(group_start>=128){
        group_start=0;ring_slot++;
        if(ring_slot>=4){
            if(!have_best){fail(4);return;}
            if(++bank>=banks){adopt();return;}
            start_bank();phase=SEED;return;
        }
        physical_block=rings[ring_slot];
    }
    start_group();
}
static void context_step(void){
    unsigned row=(physical_block<<7)+group_start+replica;
    unsigned previous_parity=group_parity;
    bool admitted=read_context(row);
#ifdef LINNET_N58_FTL_AUDIT
    if(phase==RINGS)ln_n58_vfl_snapshot_page(&vfl_group,row,admitted,volume.data,volume.raw);
#endif
    if(admitted){
        if(phase==RINGS)for(unsigned n=0;n<4;n++)if(get16(volume.data+0x68e +2*n)!=rings[n]){fail(7);return;}
        if(valid){
            if(previous_parity!=group_parity||!same(volume.group,volume.data,2048)){fail(6);return;}
        }else copy(volume.group,volume.data,2048);
        valid++;
    }else if(context_nonempty)group_suspect=true;
    if(++replica==8)group_done();
}
static void add_log(unsigned logical){
    if(nlogs>=MAX_LOGS){fail(13);return;}
    struct log_block *log=&volume.logs[nlogs++];log->block=(uint16_t)endpoint;log->logical=(uint16_t)logical;
    for(unsigned n=0;n<MAX_PAGES;n++){log->offset[n]=0xffff;log->sequence[n]=0;}
}
static void endpoint_step(void){
#ifdef INITIAL_REPLAY
    if(initial.mode){
        bool owned=false;
        for(unsigned n=0;n<initial_units();n++)
            if(get16(initial.context+512+8u*n+2)==endpoint)owned=true;
        if(owned){
            head=0;tail_failed=false;
            if(++endpoint>=usable){phase=LOGS;log_index=log_page=0;}
            return; /* Never reinterpret private INIT bytes as legacy endpoints. */
        }
    }
#endif
    int status=virtual_read(endpoint,head?0:sbpages-1);
    if(status<=0&&!head){tail_failed=status<0;head=1;return;}
    if(status<0){fail(11);return;}
    if(!status&&tail_failed){fail(11);return;}
    if(status){
        unsigned type=volume.raw[9];
        if(type==0x40||type==0x41){
            if(volume.raw[8]!=255){fail(19);return;}
            uint32_t lpn=get32(volume.raw),usn=get32(volume.raw+4);unsigned logical=lpn>>sbshift;
            if(logical>=usable-23||!sequence(usn)){fail(12);return;}
            if(!head&&type==0x41){
                if((lpn&(sbpages-1))!=sbpages-1){fail(12);return;}
                if(volume.base[logical]!=0xffff&&volume.sequence[logical]==usn){fail(14);return;}
                if(volume.base[logical]==0xffff||usn>volume.sequence[logical]){
                    volume.base[logical]=(uint16_t)endpoint;volume.sequence[logical]=usn;
                }
            }else add_log(logical);
        }else if(type!=0x43&&type!=0x44&&type!=0x45&&type!=0x46&&type!=0x47&&type!=0x49&&type!=0x4f&&type!=0x80){
            fail(15);return;
        }else if(tail_failed){fail(11);return;}
    }
    if(phase==FAILED)return;
    head=0;tail_failed=false;
    if(++endpoint>=usable){phase=LOGS;log_index=log_page=0;}
}
static void log_step(void){
    if(log_index>=nlogs){
#ifdef LINNET_N58_FTL_AUDIT
        ln_n58_ftl_recovery_begin(&recovery,&control,control_map,nlogs);
        recovery_log=recovery_page=recovery_live=recovery_maximum=0;
        phase=recovery.phase==5?READY:RECONCILE;
#else
        phase=READY;
#endif
        return;
    }
    struct log_block *log=&volume.logs[log_index];
    int status=virtual_read(log->block,log_page);
    if(status<0){fail(16);return;}
    if(status){
        uint32_t lpn=get32(volume.raw),usn=get32(volume.raw+4);unsigned logical=lpn>>sbshift,index=lpn&(sbpages-1);
        if(volume.raw[8]!=255||(volume.raw[9]!=0x40&&volume.raw[9]!=0x41)||logical!=log->logical||!sequence(usn)){fail(17);return;}
        if(volume.base[logical]!=0xffff&&usn==volume.sequence[logical]){fail(18);return;}
        if(volume.base[logical]==0xffff||usn>volume.sequence[logical]){
            for(unsigned n=0;n<log_index;n++){
                struct log_block *other=&volume.logs[n];
                if(other->logical==logical&&other->offset[index]!=0xffff&&other->sequence[index]==usn){fail(18);return;}
            }
            if(log->offset[index]==0xffff||usn>=log->sequence[index]){
                log->offset[index]=(uint16_t)log_page;log->sequence[index]=usn;
            }
        }
    }
    if(++log_page>=sbpages){log_page=0;log_index++;}
}
#ifdef LINNET_N58_FTL_AUDIT
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
static bool free_audit_begin(void){
    free_audit=(struct ln_n58_free_audit){.phase=3,.error=1};
    if(recovery.phase!=4||recovery.error||!control.ownership_ready||
       !recovery.free_count||recovery.free_count>20)return false;
    struct ln_n58_free_audit_plan plan={.epoch=admission_epoch,.chip_count=banks,
        .physical_blocks=blocks,.physical_bytes=4096u+spare,.count=recovery.free_count};
    uint32_t source[12]={control.commit_page,control.commit_usn,recovery.maximum,admission_epoch};
    for(unsigned ce=0;ce<banks;ce++){
        if(!ln_n58_vfl_snapshot_valid(&vfl_selected[ce])||factory_info[ce].state!=1||
           !ln_n58_factory_audit_valid(&factory_audit[ce],admission_epoch)||
           !factory_info[ce].repeat)return false;
        source[4+2*ce]=vfl_selected[ce].seal;source[5+2*ce]=factory[ce].seal;
    }
    for(unsigned n=0;n<plan.count;n++){
        unsigned block=recovery.free[n];
        if(!block||block>=usable||recovery.owner[block])return false;
        plan.virtual_blocks[n]=(uint16_t)block;
        for(unsigned ce=0;ce<banks;ce++){
            unsigned physical;
            if(!resolve(ce,block,&physical)||ln_n58_factory_bbt_excluded(&factory[ce],physical))return false;
            plan.physical[n][ce]=(uint16_t)physical;
        }
    }
    plan.source_seal=ln_crc32((const uint8_t *)source,sizeof(source));
    return ln_n58_free_audit_begin(&free_audit,&plan);
}
static void free_audit_step(void){
    unsigned ce,row;
    if(ln_n58_free_audit_next(&free_audit,&ce,&row)){
        uint32_t status=ln_n58_nand_raw_window(ce,row,volume.raw);
        (void)ln_n58_free_audit_page(&free_audit,ce,row,status,volume.raw);
        /* A controller/DMA failure may retain its hardware owner. Stop this
         * audit rather than generating further requests from a failed lease. */
        if(status!=1){free_audit.phase=3;free_audit.error=6;}
    }
    if(free_audit.phase!=1)phase=READY;
}
#endif
#ifdef INITIAL_REPLAY
static bool initial_original(void){
    const uint8_t *e=initial.context+LN_N58_CONTEXT_ADMISSION_OFFSET;
    if(!initial.mode||initial.epoch!=provenance_epoch||!ln_n58_nand_dma_idle()||
       !ln_n58_context_original_admission(&initial.policy,initial.context,initial.expected.context_sha256)||
       banks!=4u||blocks!=initial.expected.physical_blocks||4096u+spare!=initial.expected.physical_bytes||
       usable!=initial.policy.usable||sbpages!=512u||nlogs>MAX_LOGS||
       (control.phase!=2u&&control.phase!=3u)||control.error||!control.ownership_ready||
       control.context!=control_context||control.usable!=usable||control.pages!=sbpages||
       control.references_checked!=ln_n58_ftl_control_reference_count(&control)||
       control.commit_usn!=get32(e+48)||control.commit_page!=get32(e+52)||
       recovery.phase!=4u||recovery.error||recovery.control!=&control||recovery.historical!=control_map||
       recovery.usable!=usable||recovery.pages!=sbpages||recovery.logical!=usable-23u||
       recovery.next_base!=recovery.logical||recovery.expected_logs!=nlogs||recovery.scanned_logs!=nlogs||
       recovery.maximum!=get32(e+56)||recovery.free_count!=get32(e+60))return false;
    for(unsigned n=0;n<3;n++)if(control.controls[n]!=get16(e+64+2u*n))return false;
    struct ln_sha256 h;uint8_t sha[32];
    ln_sha256_init(&h);ln_sha256_update(&h,control_context,4096);ln_sha256_finish(&h,sha);
    if(!same(sha,e+80,32))return false;
    for(unsigned ce=0;ce<4;ce++){
        if(parity[ce]!=e[72+ce]||!ln_n58_vfl_snapshot_valid(vfl_selected+ce)||
           !same(vfl_selected[ce].data,volume.contexts[ce],2048)||
           vfl_selected[ce].first_row!=get32(e+432+4u*ce)||factory_info[ce].state!=1u||
           factory_info[ce].error||!factory_info[ce].repeat||
           !ln_n58_factory_audit_original_valid(factory_audit+ce,admission_epoch)||
           factory_audit[ce].baseline_row!=get32(e+448+4u*ce)||
           !same(factory_audit[ce].digest,e+304+32u*ce,32))return false;
        ln_sha256_init(&h);ln_sha256_update(&h,vfl_selected[ce].data,4096);
        ln_sha256_update(&h,vfl_selected[ce].metadata,10);
        uint8_t row[4];put32(row,vfl_selected[ce].first_row);ln_sha256_update(&h,row,4);ln_sha256_finish(&h,sha);
        if(!same(sha,e+176+32u*ce,32))return false;
    }
    for(unsigned n=0;n<recovery.free_count;n++){
        unsigned vb=recovery.free[n];
        if(vb!=get16(e+464+12u*n)||vb>=usable||recovery.owner[vb])return false;
        for(unsigned ce=0;ce<4;ce++){
            unsigned pb;if(!resolve(ce,vb,&pb)||pb!=get16(e+468+12u*n+2u*ce)||
               ln_n58_factory_bbt_excluded(factory+ce,pb))return false;
        }
    }
    const uint8_t domain[]={'L','N','N','4','M','A','P','2'};
    ln_sha256_init(&h);ln_sha256_update(&h,domain,8);ln_sha256_update(&h,e+16,64);
    ln_sha256_update(&h,(const uint8_t *)volume.base,(usable-23u)*2u);
    ln_sha256_update(&h,(const uint8_t *)volume.sequence,(usable-23u)*4u);
    uint8_t count[4];put32(count,nlogs);ln_sha256_update(&h,count,4);
    for(unsigned n=0;n<nlogs;n++){
        ln_sha256_update(&h,(const uint8_t *)&volume.logs[n].block,4);
        ln_sha256_update(&h,(const uint8_t *)volume.logs[n].offset,1024);
        ln_sha256_update(&h,(const uint8_t *)volume.logs[n].sequence,2048);
    }
    ln_sha256_update(&h,(const uint8_t *)recovery.map,(usable-23u)*2u);
    ln_sha256_update(&h,recovery.owner,usable);ln_sha256_update(&h,e+464,12u*recovery.free_count);
    ln_sha256_finish(&h,sha);return same(sha,e+112,32);
}
static void initial_audit_step(void){
    if(initial.next>=recovery.free_count*512u){
        if(!initial_original()){fail(25);return;}
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
        /* The private INIT pool has its own strict/owned audit. Complete it
         * and the exact stock replay before lending any rollback/close lease. */
        struct ln_n58_recovery_root expected={.state=initial.expected};
        struct ln_n58_initial_quarantine_target target;
        int enrollment=ln_n58_initial_quarantine_candidate(&expected,&target);
        if(enrollment<0||(enrollment&&
           !quarantine_remap_group(initial.epoch,&target,INITIAL_AUDIT))){fail(25);return;}
#endif
        initial.complete=true;phase=READY;return;
    }
    unsigned vb=recovery.free[initial.next/512u],page=initial.next%512u;
    bool owned=false;
    for(unsigned n=0;n<initial_units();n++)
        if(get16(initial.context+512+8u*n+2)==vb)owned=true;
    if(!owned||initial.strict_pool){
        unsigned ce=page&3u,pb;
        if(!resolve(ce,vb,&pb)||ln_n58_nand_raw_window(ce,pb*128u+page/4u,volume.raw)!=1u||
           !ln_n58_nand_dma_idle()||!erased(volume.raw,4096u+spare)){fail(26);return;}
    }
    initial.next++;
}
#endif
static void recovery_step(void){
    /* CPU-only reconciliation is bounded too: do not turn a complete data
     * scan into a long foreground loop that starves input/power services. */
    if(recovery.phase==1){
        for(unsigned n=0;n<32&&recovery.phase==1;n++){
            unsigned logical=recovery.next_base;
            ln_n58_ftl_recovery_base(&recovery,logical,volume.base[logical],volume.sequence[logical]);
        }
    }else if(recovery.phase==2){
        for(unsigned budget=0;budget<32&&recovery.phase==2;budget++){
            if(recovery_log>=nlogs){ln_n58_ftl_recovery_finish(&recovery);break;}
            const struct log_block *log=&volume.logs[recovery_log];
            unsigned selected=volume.base[log->logical];uint32_t usn=volume.sequence[log->logical];
            for(unsigned n=0;n<nlogs;n++){
                const struct log_block *other=&volume.logs[n];
                if(other->logical==log->logical&&other->offset[recovery_page]!=0xffffu&&
                   (selected==0xffffu||other->sequence[recovery_page]>usn)){
                    selected=other->block;usn=other->sequence[recovery_page];
                }
            }
            if(selected==log->block){recovery_live++;if(usn>recovery_maximum)recovery_maximum=usn;}
            if(++recovery_page==sbpages){
                ln_n58_ftl_recovery_log(&recovery,recovery_log,log->logical,log->block,recovery_live,recovery_maximum);
                recovery_log++;recovery_page=recovery_live=recovery_maximum=0;
            }
        }
    }
    /* An audit refusal never replaces the independently reconstructed reader.
     * Its error and zero write authority remain separately observable. */
    if(recovery.phase==4||recovery.phase==5){
        phase=READY;
#ifdef INITIAL_REPLAY
        if(initial.mode){
            if(!initial_original()){fail(25);return;}
            initial.next=0;phase=INITIAL_AUDIT;return;
        }
#endif
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
        if(recovery.phase==4&&free_audit_begin())phase=FREE_AUDIT;
#endif
    }
}
#endif
void ln_n58_volume_poll(void){
#ifdef INITIAL_REPLAY
    if(initial.mode&&!initial_units()){fail(25);return;}
    if(phase==INITIAL_AUDIT){initial_audit_step();return;}
#endif
    if(phase==SEED||phase==RINGS)context_step();
    else if(phase==ENDPOINTS)endpoint_step();
    else if(phase==LOGS)log_step();
#ifdef LINNET_N58_FTL_AUDIT
    else if(phase==FACTORY)factory_step();
    else if(phase==RECONCILE)recovery_step();
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
    else if(phase==FREE_AUDIT)free_audit_step();
    else if(phase==FACTORY_AUDIT)factory_audit_step();
#endif
    else if(phase==CONTROLS){
        if(control.phase==1&&control.scanned<3u*sbpages){
            unsigned block=control.controls[control.scanned/sbpages],page=control.scanned%sbpages;
            int status=virtual_read(block,page);
            ln_n58_ftl_control_page(&control,block*sbpages+page,status,volume.raw,volume.data);
        }
        if(control.phase!=1||control.scanned==3u*sbpages){
            ln_n58_ftl_control_finish(&control);
            /* An unavailable/dirty allocator does not authorize writes and
             * does not replace the separate full read-only reconstruction. */
            phase=control.phase==2||control.phase==3?REFERENCES:ENDPOINTS;
        }
    }
    else if(phase==REFERENCES){
        uint32_t ref;unsigned type,part,index=control.references_checked;
        if(ln_n58_ftl_control_reference(&control,index,&ref,&type,&part)){
            int status=virtual_read(ref/sbpages,ref%sbpages);
            ln_n58_ftl_control_reference_admit(&control,index,status,volume.raw,volume.data,control_map);
        }
        if(control.phase==4||control.references_checked==ln_n58_ftl_control_reference_count(&control)){
            ln_n58_ftl_control_ownership(&control,control_map,control_occupied);phase=ENDPOINTS;
        }
    }
#endif
}
#ifdef LINNET_N58_FTL_AUDIT
void ln_n58_volume_control_status(uint8_t out[64]){ln_n58_ftl_control_status(&control,out);}
void ln_n58_volume_control_logs(uint32_t out[16]){ln_n58_ftl_control_logs(&control,out);}
void ln_n58_volume_recovery_status(uint32_t out[16]){ln_n58_ftl_recovery_status(&recovery,out);}
void ln_n58_volume_control_append(uint32_t out[14]){ln_n58_ftl_control_append(&control,out);}
void ln_n58_volume_free_status(unsigned index,uint32_t out[14]){
    if(!out)return;
    for(unsigned n=0;n<14;n++)out[n]=0;
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
    if(!index)ln_n58_free_audit_status(&free_audit,out);
    else if(index<=2)for(unsigned n=0;n<14;n++){
        unsigned slot=(index-1u)*14u+n;
        if(slot<free_audit.plan.count)out[n]=free_audit.plan.virtual_blocks[slot];
    }
#else
    (void)index;
#endif
}
void ln_n58_volume_factory_status(unsigned ce,uint32_t out[14]){
    if(!out)return;
    for(unsigned n=0;n<14;n++)out[n]=0;
    if(ce>=4)return;
    const struct factory_progress *p=&factory_info[ce];const struct ln_n58_factory_bbt *b=&factory[ce];
    const uint32_t v[]={ce,p->state,p->error,p->reads,p->block,p->page,b->blocks,b->bitmap_bytes,
        b->reserved_count,b->excluded_count,b->seal,p->state==1&&p->repeat,phase,0};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
void ln_n58_volume_factory_audit_status(unsigned ce,uint32_t out[14]){
    if(!out)return;
    for(unsigned n=0;n<14;n++)out[n]=0;
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
    if(ce<4)ln_n58_factory_audit_status(&factory_audit[ce],out);
#else
    (void)ce;
#endif
}
void ln_n58_volume_vfl_status(unsigned ce,uint32_t out[14]){
    if(!out)return;
    for(unsigned n=0;n<14;n++)out[n]=0;
    if(ce>=banks||ce>=4)return;
    const struct ln_n58_vfl_snapshot *s=&vfl_selected[ce];
    bool ok=phase==READY&&ln_n58_vfl_snapshot_valid(s);
    const uint32_t v[]={ce,ok,s->valid_mask,s->failed_mask,s->conflict,s->first_row,
        s->valid_mask?get32(s->data):0,s->valid_mask?get32(s->data+4):0,s->seal,blocks,phase,admission_epoch,0,0};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
bool ln_n58_volume_factory_excluded(unsigned ce,unsigned physical){
    return ce>=banks||factory_info[ce].state!=1||ln_n58_factory_bbt_excluded(&factory[ce],physical);
}
void ln_n58_volume_control_tables(uint32_t out[16]){
    for(unsigned n=0;n<16;n++)out[n]=0;
    out[0]=control.references_checked;out[1]=ln_n58_ftl_control_reference_count(&control);
    out[2]=control.ownership_ready;out[3]=control.usable>23?control.usable-23:0;
    out[4]=control.free_count;out[5]=control.phase==3;out[6]=1; /* extra log semantics unqualified */
    /* out[7] remains zero: this audit cannot authorize writes or erases. */
}
#endif
static uint32_t select_page(uint32_t lpn,unsigned *selected,unsigned *page,uint32_t *usn){
    if(phase!=READY||lpn>=((usable-23)<<sbshift))return 64;
    unsigned logical=lpn>>sbshift,index=lpn&(sbpages-1);
    *selected=volume.base[logical];*page=index;*usn=volume.sequence[logical];
    for(unsigned n=0;n<nlogs;n++){
        struct log_block *log=&volume.logs[n];
        if(log->logical==logical&&log->offset[index]!=0xffff&&(*selected==0xffff||log->sequence[index]>*usn)){
            *selected=log->block;*page=log->offset[index];*usn=log->sequence[index];
        }
    }
    return *selected==0xffff?65:1;
}
uint32_t ln_n58_volume_read_page_slice(uint32_t sector,unsigned count,uint8_t *out){
    const unsigned first=sector&7u;
    if(!out||!count||count>8u-first)return 64;
    uint32_t lpn=sector>>3;unsigned selected,page;uint32_t usn;
    uint32_t status=select_page(lpn,&selected,&page,&usn);if(status!=1)return status;
    if(!cache_valid||cache_page!=lpn||cache_order!=usn){
        cache_valid=false;
        unsigned ce=page&(banks-1u),physical;
        if(page>=sbpages||!resolve(ce,selected,&physical))return 66;
        uint32_t row=(physical<<7)+(page>>bankshift);
        if(read(ce,row,parity[ce])!=1)return 66;
        /* A closed sequential block's tail supplies its ordering boundary,
         * not every page's USN. Earlier pages can retain older sequences.
         * Log winners and the closing page still require an exact match. */
        uint32_t actual_usn=get32(volume.raw+4);
        bool closed=selected==volume.base[lpn>>sbshift];
        bool sequence_ok=actual_usn==usn||(closed&&page<sbpages-1u&&actual_usn<usn&&
            seq_max-actual_usn<0x80000000u);
        if(volume.raw[8]!=255||get32(volume.raw)!=lpn||!sequence_ok||
           (volume.raw[9]!=0x40&&volume.raw[9]!=0x41)){
            if(!read_mismatch[0]){
                const uint32_t values[]={1u,lpn,selected,page,usn,ce,row,
                    get32(volume.raw),get32(volume.raw+4),get32(volume.raw+8),
                    cache_valid,phase,provenance_epoch,67u};
                for(unsigned n=0;n<14u;n++)read_mismatch[n]=values[n];
            }
            return 67;
        }
        copy(volume.scratch.cache,volume.data,4096);cache_page=lpn;
        cache_order=usn;cache_sequence=actual_usn;
        cache_ce=ce;cache_row=row;cache_valid=true;
    }
    copy(out,volume.scratch.cache+first*512u,count*512u);return 1;
}
uint32_t ln_n58_volume_read512(uint32_t sector,uint8_t out[512]){
    return ln_n58_volume_read_page_slice(sector,1,out);
}
uint32_t ln_n58_volume_source_epoch(void){return phase==READY?provenance_epoch:0;}
static bool source_separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
uint32_t ln_n58_volume_read512_source(uint32_t sector,uint32_t epoch,
    uint8_t *out,struct ln_n58_volume_source *source){
    if(!source_separate(out,512,source,sizeof(*source))||
       !source_separate(out,512,&volume,sizeof volume)||
       !source_separate(source,sizeof(*source),&volume,sizeof volume)||((uintptr_t)source&3u)||
       !epoch||phase!=READY||epoch!=provenance_epoch||!ln_n58_nand_dma_idle())return 69;
    uint32_t status=ln_n58_volume_read512(sector,out);if(status!=1)return status;
    if(!cache_valid||cache_page!=(sector>>3)||!ln_n58_nand_dma_idle())return 69;
    *source=(struct ln_n58_volume_source){.epoch=epoch,.lpn=cache_page,.sequence=cache_sequence,
        .row=cache_row,.offset=(uint16_t)((sector&7u)*512u),.bytes=512,.ce=(uint8_t)cache_ce};
    return 1;
}
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
static bool source_destination(const void *out,unsigned bytes){
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
    if(!commission_output_separate(out,bytes))return false;
#endif
    if(!bytes||!source_separate(out,bytes,&volume,sizeof(volume))||
       !source_separate(out,bytes,&control,sizeof(control))||
       !source_separate(out,bytes,&recovery,sizeof(recovery))||
       !source_separate(out,bytes,control_context,sizeof(control_context))||
       !source_separate(out,bytes,control_map,sizeof(control_map))||
       !source_separate(out,bytes,control_occupied,sizeof(control_occupied))||
       !source_separate(out,bytes,vfl_selected,sizeof(vfl_selected))||
       !source_separate(out,bytes,factory,sizeof(factory))||
       !source_separate(out,bytes,factory_audit,sizeof(factory_audit))||
       !source_separate(out,bytes,&free_audit,sizeof(free_audit)))return false;
    /* Also exclude small mapper/control globals, not only large workspaces.
     * An output alias must never change the preserved read-only session. */
#define EVIDENCE_EXCLUDE(value) do {if(!source_separate(out,bytes,&(value),sizeof(value)))return false;}while(0)
    EVIDENCE_EXCLUDE(phase);EVIDENCE_EXCLUDE(error);EVIDENCE_EXCLUDE(banks);EVIDENCE_EXCLUDE(bankshift);
    EVIDENCE_EXCLUDE(sbshift);EVIDENCE_EXCLUDE(sbpages);EVIDENCE_EXCLUDE(blocks);EVIDENCE_EXCLUDE(spare);EVIDENCE_EXCLUDE(usable);
    EVIDENCE_EXCLUDE(bank);EVIDENCE_EXCLUDE(physical_block);EVIDENCE_EXCLUDE(group_start);EVIDENCE_EXCLUDE(replica);
    EVIDENCE_EXCLUDE(valid);EVIDENCE_EXCLUDE(ring_slot);EVIDENCE_EXCLUDE(endpoint);EVIDENCE_EXCLUDE(head);
    EVIDENCE_EXCLUDE(log_index);EVIDENCE_EXCLUDE(log_page);EVIDENCE_EXCLUDE(nlogs);EVIDENCE_EXCLUDE(rings);EVIDENCE_EXCLUDE(seen_counts);
    EVIDENCE_EXCLUDE(parity);EVIDENCE_EXCLUDE(group_parity);EVIDENCE_EXCLUDE(best_count);EVIDENCE_EXCLUDE(min_count);
    EVIDENCE_EXCLUDE(max_count);EVIDENCE_EXCLUDE(seq_min);EVIDENCE_EXCLUDE(seq_max);EVIDENCE_EXCLUDE(last_hardware);
    EVIDENCE_EXCLUDE(corrected_bits);EVIDENCE_EXCLUDE(decoded_bits);EVIDENCE_EXCLUDE(cache_page);EVIDENCE_EXCLUDE(cache_sequence);
    EVIDENCE_EXCLUDE(cache_order);EVIDENCE_EXCLUDE(read_mismatch);
    EVIDENCE_EXCLUDE(provenance_epoch);EVIDENCE_EXCLUDE(cache_row);EVIDENCE_EXCLUDE(cache_ce);EVIDENCE_EXCLUDE(have_best);
    EVIDENCE_EXCLUDE(cache_valid);EVIDENCE_EXCLUDE(have_sequence);EVIDENCE_EXCLUDE(tail_failed);EVIDENCE_EXCLUDE(context_nonempty);
    EVIDENCE_EXCLUDE(group_suspect);EVIDENCE_EXCLUDE(admission_epoch);EVIDENCE_EXCLUDE(vfl_group);EVIDENCE_EXCLUDE(factory_info);
#ifdef N58_CAPTURE_AUDIT
    EVIDENCE_EXCLUDE(capture_audit);
    EVIDENCE_EXCLUDE(namespace_open);
#endif
    EVIDENCE_EXCLUDE(recovery_log);EVIDENCE_EXCLUDE(recovery_page);EVIDENCE_EXCLUDE(recovery_live);EVIDENCE_EXCLUDE(recovery_maximum);
    EVIDENCE_EXCLUDE(factory_ce);EVIDENCE_EXCLUDE(factory_floor);EVIDENCE_EXCLUDE(factory_audit_ce);
#ifdef N58_BOOT_PUBLICATION_CORE
    EVIDENCE_EXCLUDE(boot_program_owner);EVIDENCE_EXCLUDE(boot_program_epoch);EVIDENCE_EXCLUDE(boot_program_mask);
    EVIDENCE_EXCLUDE(boot_program_role);
    EVIDENCE_EXCLUDE(boot_program_unsafe);EVIDENCE_EXCLUDE(boot_program_failed);
#ifdef N58_APPLE_RESTORE_CORE
    EVIDENCE_EXCLUDE(apple_restore_binding);
#endif
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    EVIDENCE_EXCLUDE(boot_root_page);EVIDENCE_EXCLUDE(boot_root_attempted);EVIDENCE_EXCLUDE(boot_root_digest);
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE
    EVIDENCE_EXCLUDE(boot_program_interrupt);
#endif
#endif
#ifdef VOLUME_RAW_SOURCE_ENABLED
    EVIDENCE_EXCLUDE(raw_source_owner);EVIDENCE_EXCLUDE(raw_source_unsafe);
#endif
#ifdef VOLUME_RAW_WRITE_ENABLED
    EVIDENCE_EXCLUDE(raw_write_failed);
#endif
#ifdef INITIAL_REPLAY
    EVIDENCE_EXCLUDE(initial);
#endif
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
    EVIDENCE_EXCLUDE(closed_repair);
#endif
#undef EVIDENCE_EXCLUDE
    return true;
}
#endif
bool ln_n58_volume_evidence(uint32_t epoch,uint8_t *out){
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#ifdef INITIAL_REPLAY
    if(initial.mode)return false; /* Private INIT bytes are never fresh free admission. */
#endif
    if(!epoch||epoch!=provenance_epoch||phase!=READY||error||!ln_n58_nand_dma_idle()||
       !source_destination(out,1024)||
       (banks!=2u&&banks!=4u)||(blocks!=4096u&&blocks!=8192u)||
       usable<=23u||usable>blocks||sbpages!=banks*128u||nlogs>MAX_LOGS||
       (spare!=128u&&spare!=218u)||!admission_epoch||
       (control.phase!=2u&&control.phase!=3u)||control.error||!control.ownership_ready||
       control.usable!=usable||control.pages!=sbpages||control.context!=control_context||
       control.references_checked!=ln_n58_ftl_control_reference_count(&control)||
       !control.commit_usn||control.commit_usn==UINT32_MAX||
       recovery.phase!=4u||recovery.error||recovery.control!=&control||
       recovery.historical!=control_map||recovery.usable!=usable||recovery.pages!=sbpages||
       recovery.logical!=usable-23u||recovery.next_base!=recovery.logical||
       recovery.expected_logs!=nlogs||recovery.scanned_logs!=nlogs||recovery.live_logs>17u||
       recovery.free_count+recovery.live_logs!=20u||!recovery.maximum||recovery.maximum==UINT32_MAX||
       !recovery.free_count||recovery.free_count>20u||
       free_audit.phase!=2u||free_audit.error||free_audit.nonblank_mask||free_audit.failed_mask||
       free_audit.plan.epoch!=admission_epoch||free_audit.plan.count!=recovery.free_count||
       free_audit.plan.chip_count!=banks||free_audit.plan.physical_blocks!=blocks||
       free_audit.plan.physical_bytes!=4096u+spare||free_audit.page||
       free_audit.block!=recovery.free_count||free_audit.observed!=recovery.free_count*sbpages||
       free_audit.erased_mask!=(1u<<recovery.free_count)-1u)return false;

    uint8_t record[1024];for(unsigned n=0;n<1024;n++)record[n]=255;
    const uint8_t magic[]={'L','N','N','4','A','D','M','1'};copy(record,magic,8);
    const uint32_t words[]={1,1024,epoch,admission_epoch,banks,blocks,4096u+spare,usable,sbpages,
        (usable-23u)*sbpages,control.commit_usn,control.commit_page,recovery.maximum,recovery.free_count};
    for(unsigned n=0;n<14;n++)put32(record+8+4u*n,words[n]);
    for(unsigned n=0;n<3;n++){
        record[64+2u*n]=(uint8_t)control.controls[n];record[65+2u*n]=(uint8_t)(control.controls[n]>>8);
    }
    struct ln_sha256 hash;
    ln_sha256_init(&hash);ln_sha256_update(&hash,control_context,4096);ln_sha256_finish(&hash,record+80);
    uint32_t source[12]={control.commit_page,control.commit_usn,recovery.maximum,admission_epoch};
    for(unsigned ce=0;ce<banks;ce++){
        if((parity[ce]!=13u&&parity[ce]!=26u)||!ln_n58_vfl_snapshot_valid(&vfl_selected[ce])||
           factory_info[ce].state!=1u||!factory_info[ce].repeat||
           !ln_n58_factory_audit_valid(&factory_audit[ce],admission_epoch)||
           !same(vfl_selected[ce].data,volume.contexts[ce],2048))return false;
#ifdef LINNET_N58_DEVICE_VFL
        if(!ln_n58_vfl_media_layout(vfl_selected[ce].data,blocks,usable,0))return false;
#endif
        record[72+ce]=(uint8_t)parity[ce];
        ln_sha256_init(&hash);ln_sha256_update(&hash,vfl_selected[ce].data,4096);
        ln_sha256_update(&hash,vfl_selected[ce].metadata,10);
        uint8_t row[4];put32(row,vfl_selected[ce].first_row);ln_sha256_update(&hash,row,4);
        ln_sha256_finish(&hash,record+176+32u*ce);
        copy(record+304+32u*ce,factory_audit[ce].digest,32);
        put32(record+432+4u*ce,vfl_selected[ce].first_row);
        put32(record+448+4u*ce,factory_audit[ce].baseline_row);
        source[4+2u*ce]=vfl_selected[ce].seal;source[5+2u*ce]=factory[ce].seal;
    }
    if(free_audit.plan.source_seal!=ln_crc32((const uint8_t *)source,sizeof(source)))return false;
    for(unsigned n=0;n<recovery.free_count;n++){
        unsigned vb=recovery.free[n];
        if(!vb||vb>=usable||recovery.owner[vb]||vb!=free_audit.plan.virtual_blocks[n])return false;
        for(unsigned before=0;before<n;before++)if(recovery.free[before]==vb)return false;
        uint8_t *entry=record+464+12u*n;
        entry[0]=(uint8_t)vb;entry[1]=(uint8_t)(vb>>8);entry[2]=entry[3]=0;
        for(unsigned ce=0;ce<banks;ce++){
            unsigned pb;
            if(!resolve(ce,vb,&pb)||!pb||pb!=free_audit.plan.physical[n][ce]||
               ln_n58_factory_bbt_excluded(&factory[ce],pb))return false;
            for(unsigned before=0;before<n;before++)if(free_audit.plan.physical[before][ce]==pb)return false;
            for(unsigned ring=0;ring<4;ring++)if(get16(volume.contexts[ce]+0x68eu+2u*ring)==pb)return false;
            entry[4+2u*ce]=(uint8_t)pb;entry[5+2u*ce]=(uint8_t)(pb>>8);
        }
        for(unsigned ce=banks;ce<4;ce++)if(free_audit.plan.physical[n][ce])return false;
    }
    /* Bind the reconciled mapper, including replay winners and allocation
     * ownership, rather than just hashing its historical control record. */
    const uint8_t domain[]={'L','N','N','4','M','A','P','2'};
    ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);ln_sha256_update(&hash,record+16,64);
    ln_sha256_update(&hash,(const uint8_t *)volume.base,(usable-23u)*2u);
    ln_sha256_update(&hash,(const uint8_t *)volume.sequence,(usable-23u)*4u);
    uint8_t count[4];put32(count,nlogs);ln_sha256_update(&hash,count,4);
    for(unsigned n=0;n<nlogs;n++){
        ln_sha256_update(&hash,(const uint8_t *)&volume.logs[n].block,4);
        ln_sha256_update(&hash,(const uint8_t *)volume.logs[n].offset,sbpages*2u);
        ln_sha256_update(&hash,(const uint8_t *)volume.logs[n].sequence,sbpages*4u);
    }
    ln_sha256_update(&hash,(const uint8_t *)recovery.map,(usable-23u)*2u);
    ln_sha256_update(&hash,recovery.owner,usable);ln_sha256_update(&hash,record+464,12u*recovery.free_count);
    ln_sha256_finish(&hash,record+112);
    ln_sha256_init(&hash);ln_sha256_update(&hash,(const uint8_t *)source,sizeof(source));
    ln_sha256_update(&hash,record+464,12u*recovery.free_count);ln_sha256_finish(&hash,record+144);
    put32(record+1020,ln_crc32(record,1020));
    if(phase!=READY||epoch!=provenance_epoch||!ln_n58_nand_dma_idle())return false;
    copy(out,record,1024);return true;
#else
    (void)epoch;(void)out;return false;
#endif
}
#ifdef LINNET_N58_DEVICE_VFL
bool ln_n58_volume_vfl_pins(uint32_t epoch,const struct ln_n58_recovery_pins *pins){
    if(!epoch||epoch!=provenance_epoch||phase!=READY||error||!ln_n58_nand_dma_idle()||
       !pins||!pins->complete||pins->banks!=4u||banks!=4u||pins->physical_blocks!=blocks)return false;
    for(unsigned ce=0;ce<4;ce++){
        if(!ln_n58_vfl_snapshot_valid(&vfl_selected[ce])||!ln_n58_factory_bbt_pins_valid(factory+ce,pins->blocks[ce])||
           !ln_n58_vfl_media_layout(vfl_selected[ce].data,blocks,usable,pins->blocks[ce]))return false;
    }
    return true;
}
#endif
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
/* A successful census already assigns exactly one role to every usable VB.
 * Reconstruct the corresponding logical owner from that same frozen replay. */
static bool quarantine_owner(unsigned vb,uint32_t out[4]){
    if(vb>=usable)return false;
    unsigned role=recovery.owner[vb],matches=0;
    out[0]=role;out[1]=out[2]=UINT32_MAX;out[3]=0;
    if(role==0u){
        for(unsigned n=0;n<recovery.free_count;n++)if(recovery.free[n]==vb)matches++;
    }else if(role==1u){
        for(unsigned n=0;n<3u;n++)if(control.controls[n]==vb)matches++;
    }else if(role==2u){
        for(unsigned n=0;n<recovery.logical;n++)if(recovery.map[n]==vb){out[1]=n;matches++;}
    }else if(role==3u){
        for(unsigned n=0;n<nlogs;n++)if(volume.logs[n].block==vb){
            unsigned pages=0;
            for(unsigned p=0;p<sbpages;p++){
                unsigned selected,page;uint32_t sequence;
                if(select_page(volume.logs[n].logical*sbpages+p,&selected,&page,&sequence)==1u&&selected==vb)pages++;
            }
            if(pages){out[1]=volume.logs[n].logical;out[2]=n;out[3]=pages;matches++;}
        }
    }
    return matches==1u;
}
static bool quarantine_separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
#endif
bool ln_n58_volume_initial_quarantine_observe(uint32_t epoch,
    const struct ln_n58_recovery_root *root,const uint8_t admission[1024],
    const uint8_t proposal_sha256[32],uint8_t out[256]){
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    if(!root||!admission||!proposal_sha256||((uintptr_t)root&7u)||
       !source_destination(out,256)||
       !quarantine_separate(out,256,root,sizeof(*root))||
       !quarantine_separate(out,256,admission,1024)||
       !quarantine_separate(out,256,proposal_sha256,32)||
       !quarantine_separate(out,256,ln_n58_initial_quarantine_policy,512))return false;
    uint8_t current[1024];
    if(!ln_n58_volume_evidence(epoch,current)||!same(current,admission,1024)||banks!=4u||
       root->state.physical_blocks!=blocks||root->state.physical_bytes!=4096u+spare||
       root->state.usable!=usable||!same(root->state.context_sha256,admission+80,32)||
       !same((const uint8_t *)root->state.vfl_sha256,admission+176,128)||
       !same((const uint8_t *)root->state.factory_sha256,admission+304,128))return false;
    uint8_t report[256];for(unsigned n=0;n<256;n++)report[n]=255;
    const uint8_t magic[8]={'L','N','N','4','I','Q','O','1'};copy(report,magic,8);
    put32(report+8,1);put32(report+12,256);put32(report+16,2); /* unknown until complete */
    put32(report+20,epoch);put32(report+24,admission_epoch);
    put32(report+84,UINT32_MAX); /* No authenticated Recovery pins at this stage. */
    copy(report+88,admission+112,32);
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,admission,1024);ln_sha256_finish(&hash,report+120);
    copy(report+152,proposal_sha256,32);
    ln_sha256_init(&hash);ln_sha256_update(&hash,ln_n58_initial_quarantine_policy,512);ln_sha256_finish(&hash,report+184);
    put32(report+248,0);
    struct ln_n58_initial_quarantine_target target;
    int enrolled=ln_n58_initial_quarantine_candidate(root,&target);
    if(enrolled==LN_N58_INITIAL_QUARANTINE_ABSENT)put32(report+16,0);
    if(enrolled==LN_N58_INITIAL_QUARANTINE_CANDIDATE){
        put32(report+28,target.ce);put32(report+32,target.virtual_block);put32(report+36,target.physical_block);
        copy(report+216,admission+176+32u*target.ce,32);
        unsigned physical;
        uint32_t owner[4],alias_owner[4]={UINT32_MAX,UINT32_MAX,UINT32_MAX,0};
        if(resolve(target.ce,target.virtual_block,&physical)&&quarantine_owner(target.virtual_block,owner)){
            put32(report+40,physical);
            for(unsigned n=0;n<4;n++)put32(report+48+4u*n,owner[n]);
            const uint8_t *vfl=volume.contexts[target.ce];
            unsigned pool=get16(vfl+0x698u),alias=UINT32_MAX,aliases=0,pb;
            /* Invert the admitted one-way grammar without a full mapper scan.
             * A physical endpoint is its own VB or exactly one remap slot. */
            if(target.physical_block<usable&&resolve(target.ce,target.physical_block,&pb)&&pb==target.physical_block){
                alias=target.physical_block;aliases++;
            }
            if(target.physical_block>=pool&&target.physical_block<blocks){
                unsigned vb=get16(vfl+0x26u+2u*(target.physical_block-pool));
                if(vb<usable&&resolve(target.ce,vb,&pb)&&pb==target.physical_block){alias=vb;aliases++;}
            }
            bool classified=aliases==0u||(aliases==1u&&quarantine_owner(alias,alias_owner));
            if(classified){
                uint32_t flags=(physical!=target.physical_block?1u:0u)|
                    (ln_n58_factory_bbt_excluded(factory+target.ce,physical)?2u:0u)|
                    (physical>=pool?4u:0u)|
                    (ln_n58_factory_bbt_excluded(factory+target.ce,target.physical_block)?16u:0u)|
                    (target.physical_block>=pool?32u:0u);
                for(unsigned n=0;n<4;n++){
                    unsigned ring=get16(vfl+0x68eu+2u*n);
                    if(ring==physical)flags|=8u;
                    if(ring==target.physical_block)flags|=64u;
                }
                if(owner[0]==2u&&volume.base[owner[1]]!=0xffffu)flags|=128u;
                if(alias_owner[0]==2u&&volume.base[alias_owner[1]]!=0xffffu)flags|=256u;
                put32(report+44,alias);
                for(unsigned n=0;n<4;n++)put32(report+64+4u*n,alias_owner[n]);
                put32(report+80,flags);put32(report+16,1);
            }
        }
    }
    put32(report+252,ln_crc32(report,252));
    if(phase!=READY||error||epoch!=provenance_epoch||!ln_n58_nand_dma_idle())return false;
    copy(out,report,256);return true;
#else
    (void)epoch;(void)root;(void)admission;(void)proposal_sha256;(void)out;return false;
#endif
}
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
/* Both callers first obtain the entire current stock evidence. Reconstruct
 * the one-hop mapping and verify every physical copy of this selected group
 * against the exact canonical BCH frame, including the physical tail. */
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
static bool quarantine_remap_group(uint32_t epoch,const struct ln_n58_initial_quarantine_target *target,
    unsigned required_phase){
    if(!target||target->ce>=4u||!epoch||epoch!=provenance_epoch||phase!=required_phase||error||
       banks!=4u||!ln_n58_nand_dma_idle()||!control.ownership_ready||control.error||
       recovery.phase!=4u||recovery.error||recovery.control!=&control)return false;
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(raw_source_owner||raw_source_unsafe)return false;
#endif
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_unsafe||boot_program_failed)return false;
#endif
    unsigned ce=target->ce,pb;
    const struct ln_n58_vfl_snapshot *group=vfl_selected+ce;
    if(!ln_n58_vfl_snapshot_valid(group)||group->valid_mask!=255u||group->failed_mask||
       !same(volume.contexts[ce],group->data,2048)||factory[ce].blocks!=blocks||
       !resolve(ce,target->virtual_block,&pb)||!pb||
       ln_n58_initial_quarantine_replacement(target,group->data,factory+ce,usable)!=pb)return false;
    for(unsigned i=0;i<3;i++)if(!resolve(ce,control.controls[i],&pb)||pb==target->physical_block)return false;
    cache_valid=false;
    if(!ln_n58_media_page_encode(group->data,group->metadata,parity[ce],volume.scratch.original,4096u+spare))
        return false;
    for(unsigned pass=0;pass<2u;pass++)for(unsigned n=0;n<8u;n++){
        last_hardware=ln_n58_nand_raw_window(ce,group->first_row+n,volume.raw);
        if(last_hardware!=1u||!ln_n58_nand_dma_idle()||epoch!=provenance_epoch||phase!=required_phase||error||
           !same(volume.raw,volume.scratch.original,4096u+spare))
            return false;
    }
    return epoch==provenance_epoch&&phase==required_phase&&!error;
}
#endif
static bool quarantine_remap_media(uint32_t epoch,const struct ln_n58_initial_quarantine_target *target){
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    if(!target||target->ce>=4u||free_audit.phase!=2u||free_audit.error||free_audit.nonblank_mask||
       free_audit.failed_mask||free_audit.plan.epoch!=admission_epoch||
       free_audit.plan.count!=recovery.free_count||recovery.free_count>20u)return false;
    for(unsigned i=0;i<recovery.free_count;i++){
        unsigned pb;
        if(!resolve(target->ce,recovery.free[i],&pb)||pb!=free_audit.plan.physical[i][target->ce]||
           pb==target->physical_block)return false;
    }
    return quarantine_remap_group(epoch,target,READY);
#else
    (void)epoch;(void)target;return false;
#endif
}
#endif
static bool quarantine_pool(uint32_t epoch,const struct ln_n58_initial_quarantine_target *target,
    const struct ln_n58_recovery_pins *pins,bool remapped){
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    if(!target||!pins||(((uintptr_t)target|(uintptr_t)pins)&3u)||target->ce>=4u||
       !epoch||epoch!=provenance_epoch||phase!=READY||error||banks!=4u||!ln_n58_nand_dma_idle()||
       !control.ownership_ready||control.error||recovery.phase!=4u||recovery.error||
       recovery.control!=&control||recovery.free_count>20u||target->virtual_block>=usable||
       free_audit.phase!=2u||free_audit.error||
       free_audit.nonblank_mask||free_audit.failed_mask||free_audit.plan.epoch!=admission_epoch||
       free_audit.plan.count!=recovery.free_count)return false;
    unsigned matches=0,pb;
    for(unsigned i=0;i<3;i++)if(control.controls[i]==target->virtual_block)matches++;
    if(!resolve(target->ce,target->virtual_block,&pb)||ln_n58_factory_bbt_excluded(factory+target->ce,pb)||
       ln_n58_recovery_pins_protected(pins,target->ce,target->physical_block*128u))return false;
    if(!remapped&&(matches!=1u||recovery.owner[target->virtual_block]!=1u||pb!=target->physical_block))return false;
    for(unsigned i=0;i<recovery.free_count;i++)if((!remapped&&recovery.free[i]==target->virtual_block)||
        free_audit.plan.physical[i][target->ce]==target->physical_block)return false;
    uint32_t references[LN_N58_INITIAL_QUARANTINE_REFERENCES];
    if(ln_n58_ftl_control_reference_count(&control)!=LN_N58_INITIAL_QUARANTINE_REFERENCES||
       control.references_checked!=LN_N58_INITIAL_QUARANTINE_REFERENCES)return false;
    for(unsigned i=0;i<LN_N58_INITIAL_QUARANTINE_REFERENCES;i++){
        unsigned type,part;
        if(!ln_n58_ftl_control_reference(&control,i,references+i,&type,&part))return false;
    }
    unsigned alternate=ln_n58_initial_quarantine_alternate(control.controls,remapped?0u:target->virtual_block,
        control.commit_page,references);
    if(!alternate)return false;
    for(unsigned ce=0;ce<4;ce++){
        unsigned physical;
        if(!resolve(ce,alternate,&physical)||!physical||(ce==target->ce&&physical==target->physical_block)||
           ln_n58_factory_bbt_excluded(factory+ce,physical)||
           ln_n58_recovery_pins_protected(pins,ce,physical*128u))return false;
        for(unsigned n=0;n<4;n++)if(get16(volume.contexts[ce]+0x68eu+2u*n)==physical)return false;
    }
    return true;
#else
    (void)epoch;(void)target;(void)pins;(void)remapped;return false;
#endif
}
bool ln_n58_volume_initial_quarantine_control(uint32_t epoch,
    const struct ln_n58_initial_quarantine_target *target,const struct ln_n58_recovery_pins *pins){
    return LN_N58_INITIAL_QUARANTINE_REQUIRED==LN_N58_INITIAL_QUARANTINE_CONTROL&&
        quarantine_pool(epoch,target,pins,false);
}
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
bool ln_n58_volume_initial_quarantine_remap(uint32_t epoch,
    const struct ln_n58_initial_quarantine_target *target,const struct ln_n58_recovery_pins *pins){
    return quarantine_pool(epoch,target,pins,true)&&quarantine_remap_media(epoch,target);
}
#endif
bool ln_n58_volume_boot_admit(uint32_t epoch,uint8_t ids[64]){
#if (defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) || defined(LINNET_N58_BOOT_AREA_AUDIT_CANDIDATE)) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    uint8_t evidence[1024],again[64];
    if(!source_destination(ids,64)||!ln_n58_volume_evidence(epoch,evidence)||banks!=4u)return false;
    for(unsigned ce=0;ce<banks;ce++){
        /* This is a special BootROM area, not a factory-good media block.
         * The known factory profile reserves zero. Prove every virtual
         * endpoint resolves elsewhere, including the remapped virtual zero. */
        if(!ln_n58_factory_bbt_excluded(&factory[ce],0))return false;
        /* The admitted one-way grammar has only two destinations: the
         * positive virtual endpoint itself, or pool+slot (pool is positive).
         * Consequently only virtual zero could reach physical zero. Check
         * that exceptional endpoint, including resolve's alias exclusions.
         * Rewalking all endpoints here multiplies uncached table traffic and
         * can exceed the executive watchdog without adding ownership proof. */
        const uint8_t *context=volume.contexts[ce];unsigned zero;
        if(get32(context+0x6da)!=0x10001u||!get16(context+0x698)||
           !resolve(ce,0,&zero)||!zero)return false;
    }
    ln_n58_nand_identify(ids);ln_n58_nand_identify(again);
    if(!same(ids,again,64)||!ln_n58_nand_dma_idle())return false;
    for(unsigned ce=0;ce<banks;ce++){
        if(get32(ids+16u*ce)||!same(ids+4,ids+16u*ce+4,12))return false;
    }
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++){
        const struct ln_n58_nand_profile *p=ln_n58_nand_profiles+n;
        if(p->id==get32(ids+4))return p->backup_candidate&&p->blocks==blocks&&p->spare==spare
#ifdef LINNET_N58_BOOT_SETTINGS_CANDIDATE
            &&4096u+spare==LINNET_SETTINGS_PHYSICAL_BYTES
#endif
            ;
    }
#else
    (void)epoch;(void)ids;
#endif
    return false;
}
bool ln_n58_volume_boot_read(uint32_t epoch,unsigned ce,unsigned page,uint8_t out[4352]){
#if (defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) || defined(LINNET_N58_BOOT_AREA_AUDIT_CANDIDATE)) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    if(!epoch||epoch!=provenance_epoch||phase!=READY||error||ce>=banks||page>=128u||
       !ln_n58_nand_dma_idle()||!source_destination(out,4352))return false;
    if(ln_n58_nand_raw_window(ce,page,volume.raw)!=1)return false;
    copy(out,volume.raw,4352);
    if(ln_n58_nand_raw_window(ce,page,volume.raw)!=1||!ln_n58_nand_dma_idle())return false;
    /* Bytes outside the discovered physical page are not evidence. */
    return same(out,volume.raw,4096u+spare)&&phase==READY&&epoch==provenance_epoch;
#else
    (void)epoch;(void)ce;(void)page;(void)out;return false;
#endif
}
uint32_t ln_n58_volume_proposal_read(uint32_t epoch,unsigned ce,uint32_t row,uint8_t out[4352]){
#if defined(LINNET_N58_ROOT_PREPARE_CANDIDATE) && defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    if(!epoch||epoch!=provenance_epoch||phase!=READY||error||ce>=banks||row<128u||
       row>=blocks*128u||!ln_n58_nand_dma_idle()||
       !source_destination(out,4352))return 69;
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(raw_source_owner||raw_source_unsafe)return 69;
#endif
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_unsafe||boot_program_failed)return 69;
#endif
    /* Never DMA into the preparation owner's CPU workspace. The mapper owns
     * this allocation; invalidate its logical cache before borrowing scratch. */
    cache_valid=false;
    last_hardware=ln_n58_nand_raw_window(ce,row,volume.raw);
    if(last_hardware!=1u)return last_hardware;
    if(!ln_n58_nand_dma_idle()||epoch!=provenance_epoch||phase!=READY||error)return 69;
    copy(out,volume.raw,4352);return 1;
#else
    (void)epoch;(void)ce;(void)row;(void)out;return 69;
#endif
}
bool ln_n58_volume_capture_begin(uint32_t epoch,const void *owner,
    const struct ln_n58_recovery_root_scan *h,const struct ln_n58_recovery_installation *installation,
    const struct ln_n58_recovery_capture *c,const struct ln_n58_recovery_reference *reference,
    const uint8_t *map,unsigned bytes,const struct ln_n58_recovery_pins *pins,const uint8_t init[4096]){
#ifdef N58_CAPTURE_AUDIT
    if(!owner||capture_audit.started||bytes<144u||bytes>LN_N58_RECOVERY_MAP_MAX||
       (bytes-132u)%12u||!epoch||epoch!=provenance_epoch||phase!=READY||error||
       !ln_n58_nand_dma_idle()||!source_destination(h,sizeof(*h))||
       !source_destination(installation,sizeof(*installation))||!source_destination(c,sizeof(*c))||
       !source_destination(reference,sizeof(*reference))||!source_destination(map,bytes)||
       !source_destination(pins,sizeof(*pins))||!source_destination(init,4096)||
       !ln_n58_recovery_root_scan_closed(h,h->epoch)||
       !ln_n58_recovery_installation_matches(installation,&h->latest)||
       !c->complete||c->active||c->provisional||c->error||c->epoch!=h->epoch||c->mapping_epoch!=epoch||
       !c->count||c->count>1024u||c->count!=((bytes-132u)/12u)||
       !source_destination(c->slices,c->count*sizeof(*c->slices))||
       c->copied!=h->latest.recovery_bytes)return false;
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_unsafe||boot_program_failed)return false;
#endif
    static const uint8_t domain[8]={'L','N','N','4','O','P','N','1'};
    struct ln_sha256 hash;uint8_t nonce[32],ids[64];ln_sha256_init(&hash);
    ln_sha256_update(&hash,domain,8);ln_sha256_update(&hash,h->latest_digest,32);
    ln_sha256_update(&hash,installation->id,32);ln_sha256_finish(&hash,nonce);
    if(!same(nonce,c->policy.mount_nonce,32)||
       !ln_n58_recovery_pool_from_volume(h,c,reference,map,bytes,pins,1u,
            &capture_audit.pool,capture_audit.original_init)||!same(init,capture_audit.original_init,4096)||
       !ln_n58_volume_boot_admit(epoch,ids))return false;
    for(unsigned ce=0;ce<4;ce++)if(!same(ids+16u*ce+4,h->latest.state.chip_id[ce],12))return false;
    for(unsigned n=0;n<c->count;n++){
        struct ln_n58_recovery_slice slice;
        if(!ln_n58_recovery_map_slice(map,bytes,n,&slice)||
           !same((const uint8_t *)&slice,(const uint8_t *)(c->slices+n),sizeof(slice)))return false;
    }
    capture_audit.owner=owner;capture_audit.head=h;capture_audit.map=map;capture_audit.init=init;
    capture_audit.policy=c->policy;capture_audit.reference=*reference;
    capture_audit.epoch=epoch;capture_audit.scan_epoch=h->epoch;
    copy(capture_audit.root_sha256,h->latest_digest,32);ln_sha256_init(&capture_audit.hash);
    capture_audit.started=true;return true;
#else
    (void)epoch;(void)owner;(void)h;(void)installation;(void)c;(void)reference;
    (void)map;(void)bytes;(void)pins;(void)init;return false;
#endif
}
bool ln_n58_volume_capture_read(uint32_t epoch,unsigned ce,uint32_t row,uint8_t out[4352]){
#ifdef N58_CAPTURE_AUDIT
    if(!capture_audit.started||capture_audit.failed||capture_audit.complete||capture_audit.epoch!=epoch||
       capture_audit.next>=(capture_audit.reference.bytes-132u)/12u||
       !ln_n58_recovery_map_validate(&capture_audit.policy,capture_audit.map,capture_audit.reference.bytes,
            capture_audit.reference.sha256)||!same(capture_audit.init,capture_audit.original_init,4096))return false;
    struct ln_n58_recovery_slice slice;
    if(!ln_n58_recovery_map_slice(capture_audit.map,capture_audit.reference.bytes,capture_audit.next,&slice)||
       slice.ce!=ce||slice.row!=row||slice.offset>4096u||slice.bytes>4096u-slice.offset||
       capture_audit.copied>capture_audit.policy.image_bytes||
       slice.bytes>capture_audit.policy.image_bytes-capture_audit.copied)return false;
    if(!epoch||epoch!=provenance_epoch||phase!=READY||error||ce>=banks||row<128u||
       row>=blocks*128u||raw_source_owner||raw_source_unsafe||!ln_n58_nand_dma_idle()||
       !source_destination(out,4352))return false;
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_unsafe||boot_program_failed)return false;
#endif
    cache_valid=false;
    capture_audit.failed=true; /* Any failed attempt fences publication. */
    if(ln_n58_nand_raw_window(ce,row,volume.raw)!=1)return false;
    copy(out,volume.raw,4352);
    if(ln_n58_nand_raw_window(ce,row,volume.raw)!=1||!ln_n58_nand_dma_idle())return false;
    if(!same(out,volume.raw,4096u+spare)||phase!=READY||epoch!=provenance_epoch||
       ln_n58_media_page_decode(volume.raw,4096u+spare,parity[ce],true,volume.data)<0)return false;
    ln_sha256_update(&capture_audit.hash,volume.data+slice.offset,slice.bytes);
    capture_audit.next++;capture_audit.copied+=slice.bytes;
    if(capture_audit.next==(capture_audit.reference.bytes-132u)/12u){
        uint8_t digest[32];ln_sha256_finish(&capture_audit.hash,digest);
        if(capture_audit.copied!=capture_audit.policy.image_bytes||
           !same(digest,capture_audit.policy.image_sha256,32))return false;
    }
    capture_audit.failed=false;return true;
#else
    (void)epoch;(void)ce;(void)row;(void)out;return false;
#endif
}
#if defined(N58_CAPTURE_AUDIT) && defined(LINNET_N58_CLOSED_GC_CANDIDATE)
static bool capture_release_ready(uint32_t epoch,const void *owner){
    if(boot_program_unsafe||boot_program_failed||
       !ln_n58_volume_capture_complete(epoch,owner))return false;
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(raw_source_owner||raw_source_unsafe)return false;
#endif
    return true;
}
#endif
bool ln_n58_volume_capture_release(uint32_t epoch,const void *owner){
#if defined(N58_CAPTURE_AUDIT) && defined(LINNET_N58_CLOSED_GC_CANDIDATE)
    if(boot_program_owner||namespace_open.started||!capture_release_ready(epoch,owner))return false;
    capture_audit=(__typeof__(capture_audit)){0};return true;
#else
    (void)epoch;(void)owner;return false;
#endif
}
bool ln_n58_volume_capture_complete(uint32_t epoch,const void *owner){
#ifdef N58_CAPTURE_AUDIT
    if(!capture_audit.started||capture_audit.failed||!owner||owner!=capture_audit.owner||
       epoch!=capture_audit.epoch||epoch!=provenance_epoch||phase!=READY||error||!ln_n58_nand_dma_idle()||
       capture_audit.next!=(capture_audit.reference.bytes-132u)/12u||
       capture_audit.copied!=capture_audit.policy.image_bytes||
       !ln_n58_recovery_map_validate(&capture_audit.policy,capture_audit.map,capture_audit.reference.bytes,
            capture_audit.reference.sha256)||!same(capture_audit.init,capture_audit.original_init,4096))return false;
    uint8_t evidence[1024];
    if(!ln_n58_volume_evidence(epoch,evidence)||!same(evidence,capture_audit.original_init+2048u,1024))return false;
    if(!capture_audit.complete){
        const struct ln_n58_recovery_root_scan *h=capture_audit.head;
        if(!ln_n58_recovery_root_scan_closed(h,capture_audit.scan_epoch)||
           !ln_n58_recovery_root_encode(&h->latest,capture_audit.pool.canonical,capture_audit.pool.projection))return false;
        struct ln_sha256 hash;uint8_t digest[32];ln_sha256_init(&hash);
        ln_sha256_update(&hash,capture_audit.pool.canonical,4096);ln_sha256_finish(&hash,digest);
        if(!same(digest,capture_audit.root_sha256,32))return false;
        capture_audit.complete=true;
    }
    return true;
#else
    (void)epoch;(void)owner;return false;
#endif
}
bool ln_n58_volume_boot_transfer(uint32_t epoch){
#if (defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) || defined(LINNET_N58_BOOT_AREA_AUDIT_CANDIDATE)) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    extern uint32_t ln_n58_fmi_buffer_roundtrip(const uint8_t *,uint8_t *);
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_unsafe||boot_program_failed)return false;
#endif
    if(!epoch||epoch!=provenance_epoch||phase!=READY||error||!ln_n58_nand_dma_idle())return false;
    for(unsigned n=0;n<512;n++){volume.raw[n]=(uint8_t)(n*73u+(n>>3)+19u);volume.raw[512+n]=0;}
    if(ln_n58_fmi_buffer_roundtrip(volume.raw,volume.raw+512)!=1||!ln_n58_nand_dma_idle())return false;
    return same(volume.raw,volume.raw+512,512)&&phase==READY&&epoch==provenance_epoch;
#else
    (void)epoch;return false;
#endif
}
bool ln_n58_volume_boot_unsafe(void){
#ifdef N58_BOOT_PUBLICATION_CORE
    return boot_program_unsafe;
#else
    return false;
#endif
}
bool ln_n58_volume_boot_arm(uint32_t epoch,unsigned mask,const void *owner){
#ifdef LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE
    if(!owner||boot_program_owner||boot_program_unsafe||boot_program_failed||!epoch||
       epoch!=provenance_epoch||phase!=READY||error||!ln_n58_nand_dma_idle()||
       (mask!=6u&&mask!=10u&&mask!=12u))return false;
    boot_program_owner=owner;boot_program_epoch=epoch;boot_program_mask=mask;boot_program_role=BOOT_OWNER_SETTINGS;return true;
#else
    (void)epoch;(void)mask;(void)owner;return false;
#endif
}
bool ln_n58_volume_boot_idle(uint32_t epoch,const void *owner){
#ifdef N58_BOOT_PUBLICATION_CORE
    return owner&&owner==boot_program_owner&&epoch&&epoch==boot_program_epoch&&epoch==provenance_epoch&&
        phase==READY&&!error&&!boot_program_unsafe&&!boot_program_failed&&ln_n58_nand_dma_idle();
#else
    (void)epoch;(void)owner;return false;
#endif
}
bool ln_n58_volume_boot_interrupt(uint32_t epoch,const void *owner){
#if defined(LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE) && defined(LINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE)
    if(boot_program_role!=BOOT_OWNER_SETTINGS||boot_program_interrupt||!ln_n58_volume_boot_idle(epoch,owner))return false;
    boot_program_interrupt=true;return true;
#else
    (void)epoch;(void)owner;return false;
#endif
}
#if defined(LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE) || defined(LINNET_N58_CLOSED_REPAIR_CANDIDATE)
/* Commissioning retains the shared owner fence, but uses only its separately
 * phase-bound SHA-fenced backend, never this Root/settings frame writer. */
#define BOOT_REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define BOOT_FMI(o) BOOT_REG(0x38a00000u+(o))
extern bool ln_n58_nand_boot_dma_load(const uint8_t source[512]);
static bool boot_wait(uint32_t bit){
    for(unsigned n=0;n<4000000u;n++)if(BOOT_FMI(0x48)&bit){BOOT_FMI(0x48)=bit;return true;}
    return false;
}
static bool boot_command(uint8_t value){BOOT_FMI(8)=value;return boot_wait(2);}
static uint32_t boot_program_uncertain(uint32_t status){
    /* Quarantine command AND DMA uncertainty. No mapper restart, USB return or
     * another operation may reset a possibly live NAND/controller owner. */
    boot_program_unsafe=boot_program_failed=true;boot_program_mask=0;fail(90);return status;
}
static uint32_t boot_program_frame_internal(uint32_t epoch,const void *owner,unsigned ce,
    unsigned page,const uint8_t *frame,unsigned frame_bytes,bool apple_restore){
    if(!ln_n58_volume_boot_idle(epoch,owner)||(!ce&&!apple_restore)||ce>=banks||page>=128u||
       !(boot_program_mask&(1u<<ce)))return 64;
    if(apple_restore){
#ifdef N58_APPLE_RESTORE_CORE
        const struct ln_n58_apple_restore *r=apple_restore_binding.controller;
        if(!apple_restore_binding.active||apple_restore_binding.failed||!r||owner!=r||
           boot_program_role!=BOOT_OWNER_APPLE_RESTORE||r->phase!=LN_N58_APPLE_RESTORE_PROGRAM||
           ce!=r->target||page!=r->row||frame!=r->work->logical||frame_bytes!=1536u)return 64;
#else
        return 64;
#endif
    }
    /* The two complete reads precede any controller load or program command.
     * No nonblank page is ever retried and no erase exists in this backend. */
    if(ln_n58_nand_raw_window(ce,page,volume.raw)!=1||!ln_n58_nand_dma_idle())return boot_program_uncertain(80);
    if(!erased(volume.raw,4096u+spare))return 65;
    if(ln_n58_nand_raw_window(ce,page,volume.raw)!=1||!ln_n58_nand_dma_idle())return boot_program_uncertain(80);
    if(!erased(volume.raw,4096u+spare))return 65;
    cache_valid=false; /* Encoded publication uses the existing read-cache lifetime. */
    if(frame_bytes==512u){
        for(unsigned n=0;n<1536;n++)volume.data[n]=n<512?frame[n]:0;
        frame=volume.data;
    }
    if(!ln_n58_boot_page_encode(frame,volume.scratch.original,4096u+spare))return 64;
    uint32_t gates=BOOT_REG(0x3c500048u),p6=BOOT_REG(0x3cf000c0u),
        p7=BOOT_REG(0x3cf000e0u),p8=BOOT_REG(0x3cf00100u);
    BOOT_REG(0x3c500048u)=gates&~((1u<<5)|(1u<<9));
    if(BOOT_FMI(0)&(1u<<24))return boot_program_uncertain(80);
    BOOT_REG(0x3cf000c0u)=(p6&15u)|0x22222220u;
    BOOT_REG(0x3cf000e0u)=0x22222222u;
    BOOT_REG(0x3cf00100u)=(p8&0xff0000f0u)|0x00333302u;
    BOOT_FMI(4)=0x1f0e0;BOOT_FMI(0)=0x01077801u|(1u<<(ce+1));BOOT_FMI(0x48)=UINT32_MAX;
    if(!boot_command(0x80))return boot_program_uncertain(80);
    BOOT_FMI(0xc)=page<<16;BOOT_FMI(0x10)=0;BOOT_FMI(0x2c)=4;BOOT_FMI(4)=1;
    if(!boot_wait(4))return boot_program_uncertain(80);
    for(unsigned offset=0;offset<1614;offset+=512){
        if(!ln_n58_nand_boot_dma_load(volume.scratch.original+offset))return boot_program_uncertain(80);
        BOOT_FMI(0x14)=256;BOOT_FMI(0x30)=offset==1536?77:511;BOOT_FMI(4)=0xe4;
        if(!boot_wait(8))return boot_program_uncertain(80);
    }
    if(!boot_command(0x10))return boot_program_uncertain(80);
#ifdef LINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE
    if(boot_program_interrupt){boot_program_interrupt=false;ln_platform_hardware_reset();}
#endif
    BOOT_FMI(0x14)=1;if(!boot_command(0x70))return boot_program_uncertain(80);
    BOOT_FMI(4)=0xca;
    /* 4c can still hold the ready value from a PREVIOUS command. A new
     * status-match event must complete before sampling it or issuing READ.
     * Otherwise READ can arrive while PROGRAM is busy and leave the old
     * (erased) read cache selected. This is the same fresh event barrier used
     * by the existing, device-exercised raw and Boot-BCH readers. */
    if(!boot_wait(0x800000u))return boot_program_uncertain(80);
    uint32_t status=BOOT_FMI(0x4c);
    if(!(status&0x40u)||!ln_n58_nand_dma_idle())return boot_program_uncertain(80);
    BOOT_FMI(4)=0x20;BOOT_FMI(0)=0x43800;BOOT_FMI(0x48)=UINT32_MAX;
    BOOT_REG(0x3cf000c0u)=p6;BOOT_REG(0x3cf000e0u)=p7;BOOT_REG(0x3cf00100u)=p8;
    BOOT_REG(0x3c500048u)=gates;
    if(status&1u){boot_program_failed=true;boot_program_mask=0;return 81;}
    for(unsigned n=0;n<2;n++){
        if(ln_n58_nand_raw_window(ce,page,volume.raw)!=1||!ln_n58_nand_dma_idle())return boot_program_uncertain(80);
        if(!same(volume.raw,volume.scratch.original,4096u+spare)){
            boot_program_failed=true;boot_program_mask=0;return 82;
        }
    }
    return ln_n58_volume_boot_idle(epoch,owner)?1u:80u;
}
static uint32_t boot_program_frame(uint32_t epoch,const void *owner,unsigned ce,
    unsigned page,const uint8_t *frame,unsigned frame_bytes){
    return boot_program_frame_internal(epoch,owner,ce,page,frame,frame_bytes,false);
}
#endif
uint32_t ln_n58_volume_boot_program(uint32_t epoch,const void *owner,unsigned ce,
    unsigned page,const uint8_t record[512]){
#ifdef LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE
    uint32_t generation,length;
    if(boot_program_role!=BOOT_OWNER_SETTINGS||!source_destination(record,512)||!ln_state_decode(record,&generation,&length))return 64;
    return boot_program_frame(epoch,owner,ce,page,record,512);
#else
    (void)epoch;(void)owner;(void)ce;(void)page;(void)record;return 64;
#endif
}
bool ln_n58_volume_root_arm(uint32_t epoch,const void *owner,unsigned page,const uint8_t digest[32]){
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    if(!owner||boot_program_owner||boot_program_unsafe||boot_program_failed||!epoch||
       epoch!=provenance_epoch||phase!=READY||error||!ln_n58_nand_dma_idle()||
       page<2u||page>=127u||!source_destination(digest,32))return false;
    unsigned any=0;for(unsigned n=0;n<32;n++)any|=digest[n];if(!any)return false;
    copy(boot_root_digest,digest,32);boot_root_page=page;boot_root_attempted=0;
    boot_program_owner=owner;boot_program_epoch=epoch;boot_program_mask=14u;boot_program_role=BOOT_OWNER_ROOT;return true;
#else
    (void)epoch;(void)owner;(void)page;(void)digest;return false;
#endif
}
uint32_t ln_n58_volume_root_program(uint32_t epoch,const void *owner,unsigned ce,
    unsigned page,const uint8_t frame[1536]){
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    if(boot_program_role!=BOOT_OWNER_ROOT||!ln_n58_volume_boot_idle(epoch,owner)||ce<1u||ce>3u||page!=boot_root_page||
       (boot_root_attempted&(1u<<ce))||!source_destination(frame,1536)||
       !same(frame,(const uint8_t *)"LNN4JPG4",8)||get32(frame+16)!=ce-1u||
       !same(frame+32,boot_root_digest,32))return 64;
    /* Check the complete frame CRC, canonical Root digest and CLOSED initial
     * semantics as well as the typed owner's immutable digest. Invalidate
     * the read-cache identity BEFORE lending its payload to this decoder. */
    struct ln_n58_recovery_root root;cache_valid=false;
    if(!ln_n58_recovery_root_frame_record(frame,ce-1u,&root,volume.data)||
       root.state.generation!=1u||root.state.flags||
       root.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED)return 64;
    /* Consume before any command, including failures. Never retry this row. */
    boot_root_attempted|=1u<<ce;
    return boot_program_frame(epoch,owner,ce,page,frame,1536);
#else
    (void)epoch;(void)owner;(void)ce;(void)page;(void)frame;return 64;
#endif
}
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
static bool repair_root_prepare(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h,
    const struct ln_n58_recovery_root *target,bool initial_root){
    bool closing=target!=&h->latest;
    const struct ln_n58_journal_root *r=&h->latest.state;
    if(!ln_n58_recovery_root_encode(&h->latest,closed_repair.canonical,closed_repair.projection))return false;
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,closed_repair.canonical,4096);ln_sha256_finish(&hash,closed_repair.digest);
    if(!same(closed_repair.digest,h->latest_digest,32))return false;
    unsigned required=closing?7u:7u&~h->latest_pristine_mask;
    unsigned first=(r->apple_bytes+1535u)/1536u;
    if(first<2u||first>=128u||h->capacity!=128u-first)return false;
    unsigned mask=0;
    for(unsigned n=0;n<3;n++){
        if(r->anchor_bank[n]<1u||r->anchor_bank[n]>3u||h->high_water[n]>h->capacity||
           h->free_pages[n]!=h->capacity-h->high_water[n]||h->latest_page[n]>h->high_water[n]||
           ((h->latest_mask&(1u<<n))!=0)!=(h->latest_page[n]!=0)||
           ((required&(1u<<n))&&h->free_pages[n]<(closing?2u:1u)))return false;
        closed_repair.page[n]=first+h->high_water[n];
        if(required&(1u<<n))mask|=1u<<r->anchor_bank[n];
    }
    if(closing){
        if(!ln_n58_recovery_root_same_membership(&h->latest,target)||
           !ln_n58_recovery_root_encode(target,closed_repair.canonical,closed_repair.projection))return false;
        ln_sha256_init(&hash);ln_sha256_update(&hash,closed_repair.canonical,4096);
        ln_sha256_finish(&hash,closed_repair.digest);
    }
    closed_repair.root=*target;closed_repair.required=required;closed_repair.attempted=closed_repair.verified=0;
    closed_repair.epoch=epoch;closed_repair.scan_epoch=h->epoch;closed_repair.initial=initial_root;closed_repair.started=true;
    boot_program_owner=owner;boot_program_epoch=epoch;boot_program_mask=mask;boot_program_role=BOOT_OWNER_REPAIR;return true;
}
static bool stock_checkpoint_matches(const struct ln_n58_journal_root *r,const uint8_t *ids,const uint8_t *evidence){
    if(r->physical_blocks!=get32(evidence+28)||r->physical_bytes!=get32(evidence+32)||r->usable!=get32(evidence+36)||
       r->control_usn!=get32(evidence+48)||r->data_sequence!=get32(evidence+56)||
       !same(r->context_sha256,evidence+80,32)||!same((const uint8_t *)r->vfl_sha256,evidence+176,128)||
       !same((const uint8_t *)r->factory_sha256,evidence+304,128))return false;
    for(unsigned n=0;n<3;n++)if(r->controls[n]!=get16(evidence+64+2u*n)||r->anchor_bank[n]<1u||r->anchor_bank[n]>3u)return false;
    for(unsigned ce=0;ce<4;ce++)if(r->parity[ce]!=evidence[72+ce]||!same(r->chip_id[ce],ids+16u*ce+4,12))return false;
    return true;
}
#endif
bool ln_n58_volume_closed_repair_arm(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h){
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
    if(!owner||closed_repair.started||boot_program_owner||boot_program_unsafe||boot_program_failed||
       !source_destination(h,sizeof(*h))||((uintptr_t)h&7u)||!h->complete||h->active||h->error||h->unsafe_latched||
       h->unreadable_mask||!h->epoch||h->epoch==UINT32_MAX||!h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       !h->latest_mask||(h->latest_mask&~7u)||(h->latest_pristine_mask&~h->latest_mask)||h->latest_pristine_mask==7u||
       h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_CLOSED||h->latest.state.flags||
       h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE)return false;
    uint8_t ids[64],evidence[1024];
    if(!ln_n58_volume_boot_admit(epoch,ids)||!ln_n58_volume_evidence(epoch,evidence))return false;
    if(!stock_checkpoint_matches(&h->latest.state,ids,evidence))return false;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
    struct ln_n58_initial_quarantine_target suspect;
    int enrollment=ln_n58_initial_quarantine_candidate(&h->latest,&suspect);
    if(enrollment<0||(enrollment&&!quarantine_remap_media(epoch,&suspect)))return false;
#endif
    return repair_root_prepare(epoch,owner,h,&h->latest,false);
#else
    (void)epoch;(void)owner;(void)h;return false;
#endif
}
bool ln_n58_volume_drain_close_arm(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h,
    const uint8_t *context,const struct ln_n58_recovery_installation *installation,const uint8_t *image,
    unsigned image_bytes,uint8_t digest[32]){
#if defined(LINNET_N58_CLOSED_REPAIR_CANDIDATE) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)
    if(!owner||closed_repair.started||boot_program_owner||boot_program_unsafe||boot_program_failed||
       !source_destination(h,sizeof(*h))||((uintptr_t)h&7u)||!h->complete||h->active||h->error||h->unsafe_latched||
       h->unreadable_mask||!h->epoch||h->epoch==UINT32_MAX||!h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       h->latest_mask!=7u||h->latest_pristine_mask!=7u||h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_DRAIN||
       !source_destination(context,4096)||!source_destination(installation,sizeof(*installation))||
       !source_destination(image,image_bytes)||!source_destination(digest,32)||
       !source_separate(digest,32,h,sizeof(*h))||!source_separate(digest,32,context,4096)||
       !source_separate(digest,32,installation,sizeof(*installation))||!source_separate(digest,32,image,image_bytes))return false;
    struct ln_n58_recovery_root target;
    struct ln_image_info info;
    uint8_t ids[64],evidence[1024];
    if(!ln_n58_recovery_installation_matches(installation,&h->latest)||
       !ln_n58_recovery_installation_image(installation,image,image_bytes,&info)||
       !ln_n58_context_prepare_close(&h->latest,h->latest_digest,context,&target)||
       !ln_n58_volume_boot_admit(epoch,ids)||!ln_n58_volume_evidence(epoch,evidence)||
       !stock_checkpoint_matches(&target.state,ids,evidence))return false;

#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
    struct ln_n58_initial_quarantine_target suspect;
    int enrollment=ln_n58_initial_quarantine_candidate(&target,&suspect);
    if(enrollment<0||(enrollment&&!quarantine_remap_media(epoch,&suspect)))return false;
#endif
    /* The audited free list covers every stock allocation group. A retired
     * unit must resolve to a different physical block under the selected VFL. */
    unsigned free_count=get32(evidence+60),expected_free[4]={0};
    if(!free_count||free_count>20u)return false;
    for(unsigned i=0;i<get32(context+60);i++){
        const uint8_t *unit=context+512+8u*i;
        unsigned physical=get16(unit),ce=unit[4];
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
        if(enrollment&&ce==suspect.ce&&physical==suspect.physical_block)return false;
#endif
        if(unit[5]==LN_N58_CONTEXT_RETIRED){
            const uint8_t *vfl=volume.contexts[ce];
            unsigned pool=get16(vfl+0x698u),replacement;
            if(!pool||pool>=blocks||physical>=blocks)return false;
            if(physical>=pool){
                /* An old replacement is retired by consuming its spare
                 * entry. It is outside the virtual block address range. */
                unsigned slot=physical-pool;
                if(slot>=get16(vfl+0x16u)||get16(vfl+0x26u+2u*slot)!=UINT16_MAX)return false;
            }else if(!resolve(ce,physical,&replacement)||replacement==physical)return false;
            continue;
        }
        if(unit[5]!=LN_N58_CONTEXT_DATA)return false;
        unsigned group;
        for(group=0;group<free_count;group++){
            const uint8_t *entry=evidence+464+12u*group;
            if(get16(entry)==get16(unit+2)&&get16(entry+4+2*ce)==physical)break;
        }
        if(group==free_count||(expected_free[ce]&(1u<<group)))return false;
        expected_free[ce]|=1u<<group;
    }
    for(unsigned ce=0;ce<4;ce++)if(expected_free[ce]!=(1u<<free_count)-1u)return false;
    if(!repair_root_prepare(epoch,owner,h,&target,false))return false;
    copy(digest,closed_repair.digest,32);
    return true;
#else
    (void)epoch;(void)owner;(void)h;(void)context;(void)installation;(void)image;(void)image_bytes;(void)digest;
    return false;
#endif
}
bool ln_n58_volume_initial_root_repair_arm(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h){
#if defined(LINNET_N58_CLOSED_REPAIR_CANDIDATE) && defined(INITIAL_REPLAY)
    if(!owner||closed_repair.started||boot_program_owner||boot_program_unsafe||boot_program_failed||
       !source_destination(h,sizeof(*h))||((uintptr_t)h&7u)||!h->complete||h->active||h->error||h->unsafe_latched||
       h->unreadable_mask||!h->epoch||h->epoch==UINT32_MAX||!h->capacity||h->capacity>126u||h->next!=3u*h->capacity||
       !h->latest_mask||(h->latest_mask&~7u)||(h->latest_pristine_mask&~h->latest_mask)||h->latest_pristine_mask==7u||
       h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL||h->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||
       h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||!initial.mode||!initial.complete||initial.released||
       epoch!=initial.epoch||phase!=READY||!initial_original()||
       !same((const uint8_t *)&h->latest.state,(const uint8_t *)&initial.expected,sizeof(initial.expected)))return false;
    uint8_t ids[64],again[64];ln_n58_nand_identify(ids);ln_n58_nand_identify(again);
    if(!same(ids,again,64)||!ln_n58_nand_dma_idle())return false;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==get32(ids+4)){if(profile)return false;profile=ln_n58_nand_profiles+n;}
    if(!profile||!profile->backup_candidate||profile->blocks!=blocks||profile->spare!=spare)return false;
    for(unsigned ce=0;ce<4;ce++){
        unsigned zero;
        if(get32(ids+16u*ce)||!same(ids+16u*ce+4,ids+4,12)||!same(ids+16u*ce+4,initial.expected.chip_id[ce],12)||
           !ln_n58_factory_bbt_excluded(factory+ce,0)||!resolve(ce,0,&zero)||!zero)return false;
    }
    return repair_root_prepare(epoch,owner,h,&h->latest,true);
#else
    (void)epoch;(void)owner;(void)h;return false;
#endif
}
static uint32_t repair_root_program(uint32_t epoch,const void *owner,unsigned member){
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
    if(boot_program_role!=BOOT_OWNER_REPAIR||!closed_repair.started||epoch!=closed_repair.epoch||!ln_n58_volume_boot_idle(epoch,owner)||member>=3u||
       !(closed_repair.required&(1u<<member))||(closed_repair.attempted&(1u<<member)))return 64;
    struct ln_sha256 hash;uint8_t sha[32];ln_sha256_init(&hash);ln_sha256_update(&hash,closed_repair.canonical,4096);ln_sha256_finish(&hash,sha);
    if(!same(sha,closed_repair.digest,32)||!ln_n58_recovery_root_frame_encode(closed_repair.canonical,member,
        closed_repair.frame,closed_repair.projection))return 64;
    closed_repair.attempted|=1u<<member;
    uint32_t status=boot_program_frame(epoch,owner,closed_repair.root.state.anchor_bank[member],closed_repair.page[member],closed_repair.frame,1536);
    if(status==1u)closed_repair.verified|=1u<<member;
    else{boot_program_failed=true;boot_program_mask=0;}
    return status;
#else
    (void)epoch;(void)owner;(void)member;return 64;
#endif
}
uint32_t ln_n58_volume_closed_repair_program(uint32_t epoch,const void *owner,unsigned member){
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
    if(closed_repair.initial)return 64;
#endif
    return repair_root_program(epoch,owner,member);
}
uint32_t ln_n58_volume_initial_root_repair_program(uint32_t epoch,const void *owner,unsigned member){
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
    if(!closed_repair.initial)return 64;
#endif
    return repair_root_program(epoch,owner,member);
}
static bool repair_root_release(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h,bool initial_root){
#ifdef LINNET_N58_CLOSED_REPAIR_CANDIDATE
    if(boot_program_role!=BOOT_OWNER_REPAIR||!closed_repair.started||closed_repair.initial!=initial_root||epoch!=closed_repair.epoch||closed_repair.verified!=closed_repair.required||
       !ln_n58_volume_boot_idle(epoch,owner)||!source_destination(h,sizeof(*h))||h->epoch<=closed_repair.scan_epoch||
       !h->complete||h->active||h->error||h->unsafe_latched||h->unreadable_mask||h->latest_mask!=7u||h->latest_pristine_mask!=7u||
       !h->capacity||h->capacity>126u||h->next!=3u*h->capacity||!same(h->latest_digest,closed_repair.digest,32))return false;
    if(initial_root){
#ifdef INITIAL_REPLAY
        if(h->latest.native_ownership!=LN_N58_RECOVERY_NATIVE_INITIAL||h->latest.state.flags!=LN_N58_JOURNAL_ROOT_OPEN||
           h->latest.state.phase!=LN_N58_JOURNAL_ROOT_STABLE||ln_n58_volume_initial_epoch()!=epoch||!initial_original())return false;
#else
        return false;
#endif
    }else if(!ln_n58_recovery_root_scan_closed(h,h->epoch))return false;
    struct ln_sha256 hash;uint8_t sha[32];
    if(!ln_n58_recovery_root_encode(&h->latest,closed_repair.canonical,closed_repair.projection))return false;
    ln_sha256_init(&hash);ln_sha256_update(&hash,closed_repair.canonical,4096);ln_sha256_finish(&hash,sha);
    if(!same(sha,closed_repair.digest,32))return false;
    boot_program_owner=0;boot_program_mask=0;boot_program_role=BOOT_OWNER_NONE;return true;
#else
    (void)epoch;(void)owner;(void)h;(void)initial_root;return false;
#endif
}
bool ln_n58_volume_closed_repair_release(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h){
    return repair_root_release(epoch,owner,h,false);
}
#ifdef N58_APPLE_RESTORE_CORE
static bool apple_restore_current(void){
    const struct ln_n58_apple_restore *r=apple_restore_binding.controller;
    return apple_restore_binding.active&&!apple_restore_binding.failed&&r&&r->active&&!r->unsafe_latched&&
        r->epoch==apple_restore_binding.epoch&&boot_program_role==BOOT_OWNER_APPLE_RESTORE&&
        ln_n58_volume_boot_idle(apple_restore_binding.epoch,r);
}
static enum ln_n58_recovery_read_result apple_restore_status(uint32_t status){
    if(status==1u)return LN_N58_RECOVERY_READ_IDLE;
    apple_restore_binding.failed=true;boot_program_failed=true;boot_program_mask=0;
    return boot_program_unsafe?LN_N58_RECOVERY_READ_UNCERTAIN:LN_N58_RECOVERY_READ_FAILED;
}
static enum ln_n58_recovery_read_result apple_restore_read(void *context,unsigned ce,unsigned row,uint8_t *out,unsigned bytes){
    struct ln_n58_apple_restore *r=apple_restore_binding.controller;
    if(context!=&apple_restore_binding||!apple_restore_current()||!r||out!=r->work->raw||
       bytes!=r->physical_bytes||row>=128u||ce>=4u)return LN_N58_RECOVERY_READ_FAILED;
    if(r->phase==LN_N58_APPLE_RESTORE_SCAN){
        unsigned role=r->row/128u;
        if(role>=4u||row!=r->row%128u||ce!=(role?r->work->expected.state.anchor_bank[role-1u]:0u))return LN_N58_RECOVERY_READ_FAILED;
    }else if((r->phase!=LN_N58_APPLE_RESTORE_PROBE&&r->phase!=LN_N58_APPLE_RESTORE_BLANK&&
              r->phase!=LN_N58_APPLE_RESTORE_PREPARE&&r->phase!=LN_N58_APPLE_RESTORE_VERIFY)||
             ce!=r->target||row!=r->row)return LN_N58_RECOVERY_READ_FAILED;
    if(!ln_n58_volume_boot_read(r->epoch,ce,row,out)){
        /* A failed physical read cannot establish reusable controller state. */
        (void)boot_program_uncertain(80);return apple_restore_status(80);
    }
    return LN_N58_RECOVERY_READ_IDLE;
}
static enum ln_n58_recovery_read_result apple_restore_erase(void *context,unsigned ce){
    struct ln_n58_apple_restore *r=apple_restore_binding.controller;
    if(context!=&apple_restore_binding||!apple_restore_current()||!r||
       r->phase!=LN_N58_APPLE_RESTORE_ERASE||ce!=r->target||ce>=4u||r->row||
       (apple_restore_binding.erased&(1u<<ce))||(ce&&!(r->verified&1u)))return LN_N58_RECOVERY_READ_FAILED;
    apple_restore_binding.erased|=1u<<ce;cache_valid=false;
    uint32_t gates=BOOT_REG(0x3c500048u),p6=BOOT_REG(0x3cf000c0u),
        p7=BOOT_REG(0x3cf000e0u),p8=BOOT_REG(0x3cf00100u);
    BOOT_REG(0x3c500048u)=gates&~((1u<<5)|(1u<<9));
    if(BOOT_FMI(0)&(1u<<24))return apple_restore_status(boot_program_uncertain(80));
    BOOT_REG(0x3cf000c0u)=(p6&15u)|0x22222220u;BOOT_REG(0x3cf000e0u)=0x22222222u;
    BOOT_REG(0x3cf00100u)=(p8&0xff0000f0u)|0x00333302u;
    BOOT_FMI(4)=0x1f0e0;BOOT_FMI(0)=0x01077801u|(1u<<(ce+1u));BOOT_FMI(0x48)=UINT32_MAX;
    if(!boot_command(0x60))return apple_restore_status(boot_program_uncertain(80));
    BOOT_FMI(0xc)=0;BOOT_FMI(0x10)=0;BOOT_FMI(0x2c)=2;BOOT_FMI(4)=1;
    if(!boot_wait(4)||!boot_command(0xd0))return apple_restore_status(boot_program_uncertain(80));
    BOOT_FMI(0x14)=1;
    if(!boot_command(0x70))return apple_restore_status(boot_program_uncertain(80));
    BOOT_FMI(4)=0xca;
    if(!boot_wait(0x800000u))return apple_restore_status(boot_program_uncertain(80));
    uint32_t status=BOOT_FMI(0x4c);
    if(!(status&0x40u)||!ln_n58_nand_dma_idle())return apple_restore_status(boot_program_uncertain(80));
    BOOT_FMI(4)=0x20;BOOT_FMI(0)=0x43800;BOOT_FMI(0x48)=UINT32_MAX;
    BOOT_REG(0x3cf000c0u)=p6;BOOT_REG(0x3cf000e0u)=p7;BOOT_REG(0x3cf00100u)=p8;BOOT_REG(0x3c500048u)=gates;
    return apple_restore_status(status&1u?81u:1u);
}
static enum ln_n58_recovery_read_result apple_restore_program(void *context,unsigned ce,unsigned row,const uint8_t *encoded,unsigned bytes){
    struct ln_n58_apple_restore *r=apple_restore_binding.controller;
    if(context!=&apple_restore_binding||!apple_restore_current()||!r||
       r->phase!=LN_N58_APPLE_RESTORE_PROGRAM||ce!=r->target||row!=r->row||
       encoded!=r->work->encoded||bytes!=r->physical_bytes||!(apple_restore_binding.erased&(1u<<ce)))return LN_N58_RECOVERY_READ_FAILED;
    if(!ln_n58_boot_page_encode(r->work->logical,volume.scratch.original,bytes)||
       !same(encoded,volume.scratch.original,bytes))return LN_N58_RECOVERY_READ_FAILED;
    return apple_restore_status(boot_program_frame_internal(r->epoch,r,ce,row,r->work->logical,1536u,true));
}
static enum ln_n58_recovery_read_result apple_restore_idle(void *context){
    struct ln_n58_apple_restore *r=apple_restore_binding.controller;
    if(context!=&apple_restore_binding||!apple_restore_current()||!r||
       r->phase!=LN_N58_APPLE_RESTORE_IDLE||r->verified!=15u||apple_restore_binding.erased!=15u)return LN_N58_RECOVERY_READ_FAILED;
    apple_restore_binding.active=false;boot_program_owner=0;boot_program_mask=0;boot_program_role=BOOT_OWNER_NONE;
    return LN_N58_RECOVERY_READ_IDLE;
}
#endif
bool ln_n58_volume_apple_restore_begin(uint32_t epoch,struct ln_n58_apple_restore *r,
    struct ln_n58_apple_restore_work *w,const struct ln_n58_recovery_region *region,
    const struct ln_n58_recovery_installation *installation,const uint8_t *image,unsigned image_bytes,
    uint8_t *prefix,unsigned capacity,uint32_t now,uint32_t timeout){
#ifdef N58_APPLE_RESTORE_CORE
    if(!source_destination(r,sizeof(*r))||!source_destination(w,sizeof(*w))||
       !source_destination(region,sizeof(*region))||!source_destination(installation,sizeof(*installation))||
       !source_destination(image,image_bytes)||!source_destination(prefix,capacity)||
       (uintptr_t)r!=LN_N58_CODEC_START||(uintptr_t)w!=((LN_N58_CODEC_START+sizeof(*r)+7u)&~7u)||
       sizeof(*r)+7u+sizeof(*w)>LN_N58_CODEC_BYTES||(uintptr_t)prefix!=LN_N58_ROOT_GC_PREFIX_START||
       capacity!=LN_N58_ROOT_GC_PREFIX_BYTES||apple_restore_binding.controller||boot_program_owner||
       boot_program_unsafe||boot_program_failed||!closed_repair.started||closed_repair.initial||
       closed_repair.epoch!=epoch||closed_repair.verified!=closed_repair.required||
       !same(region->scan.latest_digest,closed_repair.digest,32)||
       !ln_n58_recovery_root_scan_closed(&region->scan,region->epoch))return false;
    uint8_t ids[64],evidence[1024];struct ln_image_info info;
    if(!ln_n58_volume_boot_admit(epoch,ids)||!ln_n58_volume_evidence(epoch,evidence)||
       !stock_checkpoint_matches(&region->scan.latest.state,ids,evidence)||
       !ln_n58_recovery_installation_matches(installation,&region->scan.latest)||
       !ln_n58_recovery_installation_image(installation,image,image_bytes,&info))return false;
    const struct ln_n58_apple_restore_io io={.context=&apple_restore_binding,.read=apple_restore_read,
        .erase=apple_restore_erase,.program=apple_restore_program,.idle=apple_restore_idle};
    if(!ln_n58_apple_restore_begin(r,installation,region,&io,prefix,capacity,w,epoch,now,timeout))return false;
    apple_restore_binding.controller=r;apple_restore_binding.epoch=epoch;apple_restore_binding.active=true;
    boot_program_owner=r;boot_program_epoch=epoch;boot_program_mask=15u;boot_program_role=BOOT_OWNER_APPLE_RESTORE;
    return true;
#else
    (void)epoch;(void)r;(void)w;(void)region;(void)installation;(void)image;(void)image_bytes;
    (void)prefix;(void)capacity;(void)now;(void)timeout;return false;
#endif
}
bool ln_n58_volume_initial_root_repair_release(uint32_t epoch,const void *owner,const struct ln_n58_recovery_root_scan *h){
    return repair_root_release(epoch,owner,h,true);
}
#include "namespace_open.inc"
bool ln_n58_volume_raw_claim(const void *cookie){
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(!cookie||phase!=OFF||raw_source_owner||raw_source_unsafe||!ln_n58_nand_dma_idle())return false;
#ifdef N58_BOOT_PUBLICATION_CORE
    if(boot_program_owner||boot_program_unsafe||boot_program_failed)return false;
#endif
    raw_source_owner=cookie;
#ifdef VOLUME_RAW_WRITE_ENABLED
    raw_write_failed=false;
#endif
    return true;
#else
    (void)cookie;return false;
#endif
}
bool ln_n58_volume_raw_release(const void *cookie){
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(!cookie||cookie!=raw_source_owner||raw_source_unsafe||phase!=OFF||!ln_n58_nand_dma_idle())return false;
    raw_source_owner=0;return true;
#else
    (void)cookie;return false;
#endif
}
void ln_n58_volume_raw_quarantine(const void *cookie){
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(cookie&&cookie==raw_source_owner)raw_source_unsafe=true;
#else
    (void)cookie;
#endif
}
uint32_t ln_n58_volume_raw_read(const void *cookie,unsigned ce,uint32_t row,unsigned bytes,uint8_t *out){
#ifdef VOLUME_RAW_SOURCE_ENABLED
    if(!cookie||cookie!=raw_source_owner||raw_source_unsafe||phase!=OFF||!ln_n58_nand_dma_idle()||
       (bytes!=4224u&&bytes!=4314u))return 6;
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
    if(!source_destination(out,bytes))return 6;
#else
    if(!source_separate(out,bytes,&volume,sizeof(volume)))return 6;
#define RAW_EXCLUDE(value) do {if(!source_separate(out,bytes,&(value),sizeof(value)))return 6;}while(0)
    RAW_EXCLUDE(phase);RAW_EXCLUDE(error);RAW_EXCLUDE(banks);RAW_EXCLUDE(bankshift);RAW_EXCLUDE(sbshift);
    RAW_EXCLUDE(sbpages);RAW_EXCLUDE(blocks);RAW_EXCLUDE(spare);RAW_EXCLUDE(usable);RAW_EXCLUDE(bank);
    RAW_EXCLUDE(physical_block);RAW_EXCLUDE(group_start);RAW_EXCLUDE(replica);RAW_EXCLUDE(valid);
    RAW_EXCLUDE(ring_slot);RAW_EXCLUDE(endpoint);RAW_EXCLUDE(head);RAW_EXCLUDE(log_index);RAW_EXCLUDE(log_page);
    RAW_EXCLUDE(nlogs);RAW_EXCLUDE(rings);RAW_EXCLUDE(seen_counts);RAW_EXCLUDE(parity);RAW_EXCLUDE(group_parity);
    RAW_EXCLUDE(best_count);RAW_EXCLUDE(min_count);RAW_EXCLUDE(max_count);RAW_EXCLUDE(seq_min);RAW_EXCLUDE(seq_max);
    RAW_EXCLUDE(last_hardware);RAW_EXCLUDE(corrected_bits);RAW_EXCLUDE(decoded_bits);RAW_EXCLUDE(cache_page);
    RAW_EXCLUDE(cache_sequence);RAW_EXCLUDE(provenance_epoch);RAW_EXCLUDE(cache_row);RAW_EXCLUDE(cache_ce);
    RAW_EXCLUDE(cache_order);RAW_EXCLUDE(read_mismatch);
    RAW_EXCLUDE(have_best);RAW_EXCLUDE(cache_valid);RAW_EXCLUDE(have_sequence);RAW_EXCLUDE(tail_failed);
    RAW_EXCLUDE(context_nonempty);RAW_EXCLUDE(group_suspect);RAW_EXCLUDE(raw_source_owner);RAW_EXCLUDE(raw_source_unsafe);
#undef RAW_EXCLUDE
#endif
    uint32_t status=ln_n58_nand_raw_window(ce,row,volume.raw);
    if(status!=1u||!ln_n58_nand_dma_idle()){raw_source_unsafe=true;return 6;}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    /* The completed DMA buffer is 32-byte aligned. Admission excludes every
     * overlap with volume; the ordinary RAM copy preserves the spare tail. */
    ln_memory_copy(out,volume.raw,bytes);
#else
    copy(out,volume.raw,bytes);
#endif
    return 1;
#else
    (void)cookie;(void)ce;(void)row;(void)bytes;(void)out;return 6;
#endif
}
#ifdef VOLUME_RAW_WRITE_ENABLED
static uint32_t raw_write_observation[4];
static uint32_t raw_write_observe(unsigned operation,unsigned ce,uint32_t row,uint32_t status){
    raw_write_observation[0]=operation;raw_write_observation[1]=ce;
    raw_write_observation[2]=row;raw_write_observation[3]=status;return status;
}
static uint32_t raw_write_current(const void *cookie){
    if(!cookie||cookie!=raw_source_owner)return 64;
    if(raw_source_unsafe)return 6;
    if(phase!=OFF||!ln_n58_nand_dma_idle()){raw_source_unsafe=true;return 6;}
    return raw_write_failed?64u:1u;
}
static uint32_t raw_write_result(uint32_t status){
    /* A known failure consumes this owner's mutation lifetime. Reads may still
     * inventory the damage. A new write needs release, a fresh higher source
     * epoch and the native namespace's independent recovery/admission. */
    if(!ln_n58_nand_dma_idle()){raw_source_unsafe=true;return 6;}
    if(status!=1u)raw_write_failed=true;
    return status;
}
#endif
void ln_n58_volume_raw_write_diagnostics(uint32_t out[4]){
    for(unsigned n=0;n<4u;n++){
#ifdef VOLUME_RAW_WRITE_ENABLED
        out[n]=raw_write_observation[n];
#else
        out[n]=0;
#endif
    }
}
uint32_t ln_n58_volume_raw_program(const void *cookie,unsigned ce,uint32_t row,
                                 unsigned bytes,const uint8_t *encoded){
#ifdef VOLUME_RAW_WRITE_ENABLED
    uint32_t status=raw_write_current(cookie);if(status!=1u)return raw_write_observe(1u,ce,row,status);
    if(ce>=4u||row<128u||
       (bytes!=4224u&&bytes!=4314u)||!source_destination(encoded,bytes))return raw_write_observe(1u,ce,row,64u);
    cache_valid=false;
    /* Use only the existing uncached mapper allocation. Caller CPU bytes never
     * become a DMA source; the backend copies one chunk into data[0..511]. */
    return raw_write_observe(1u,ce,row,raw_write_result(ln_n58_nand_write_page(ce,row,encoded,bytes,volume.data,volume.raw)));
#else
    (void)cookie;(void)ce;(void)row;(void)bytes;(void)encoded;return 64;
#endif
}
uint32_t ln_n58_volume_raw_program_data(const void *cookie,unsigned ce,uint32_t row,
                                 unsigned bytes,unsigned parity,const uint8_t *encoded){
#ifdef VOLUME_RAW_WRITE_ENABLED
    uint32_t status=raw_write_current(cookie);if(status!=1u)return raw_write_observe(1u,ce,row,status);
    if(ce>=4u||row<128u||
       (bytes!=4224u&&bytes!=4314u)||!source_destination(encoded,bytes))return raw_write_observe(1u,ce,row,64u);
    cache_valid=false;
    /* Use only the existing uncached mapper allocation. Caller CPU bytes never
     * become a DMA source; the backend copies one chunk into data[0..511]. */
    return raw_write_observe(1u,ce,row,raw_write_result(ln_n58_nand_write_page_data(ce,row,encoded,bytes,parity,volume.data,volume.raw)));
#else
    (void)cookie;(void)ce;(void)row;(void)bytes;(void)parity;(void)encoded;return 64;
#endif
}
uint32_t ln_n58_volume_raw_erase(const void *cookie,unsigned ce,unsigned block,unsigned bytes){
#ifdef VOLUME_RAW_WRITE_ENABLED
    uint32_t status=raw_write_current(cookie);if(status!=1u)return raw_write_observe(2u,ce,block*128u,status);
    if(ce>=4u||!block||
       (bytes!=4224u&&bytes!=4314u))return raw_write_observe(2u,ce,block*128u,64u);
    cache_valid=false;
    return raw_write_observe(2u,ce,block*128u,raw_write_result(ln_n58_nand_erase_owned_block(ce,block,bytes,volume.raw)));
#else
    (void)cookie;(void)ce;(void)block;(void)bytes;return 64;
#endif
}
uint32_t ln_n58_volume_raw_boot_program(const void *cookie,unsigned ce,unsigned page,unsigned bytes,const uint8_t *encoded){
#ifdef VOLUME_RAW_WRITE_ENABLED
    uint32_t status=raw_write_current(cookie);if(status!=1u)return status;
    if(ce<1u||ce>3u||page<2u||page>=128u||(bytes!=4224u&&bytes!=4314u)||
       !source_destination(encoded,bytes))return 64;
    cache_valid=false;
    return raw_write_result(ln_n58_nand_write_page(ce,page,encoded,bytes,volume.data,volume.raw));
#else
    (void)cookie;(void)ce;(void)page;(void)bytes;(void)encoded;return 64;
#endif
}
uint32_t ln_n58_volume_raw_close_program(const void *cookie,unsigned ce,unsigned page,unsigned bytes,const uint8_t *encoded){
    return ln_n58_volume_raw_boot_program(cookie,ce,page,bytes,encoded);
}
uint32_t ln_n58_volume_raw_rebuild_program(const void *cookie,unsigned ce,unsigned page,unsigned bytes,const uint8_t *encoded){
#ifdef VOLUME_RAW_WRITE_ENABLED
    uint32_t status=raw_write_current(cookie);if(status!=1u)return status;
    if(ce<1u||ce>3u||page>=128u||(bytes!=4224u&&bytes!=4314u)||!source_destination(encoded,bytes))return 64;
    cache_valid=false;
    return raw_write_result(ln_n58_nand_write_page(ce,page,encoded,bytes,volume.data,volume.raw));
#else
    (void)cookie;(void)ce;(void)page;(void)bytes;(void)encoded;return 64;
#endif
}
uint32_t ln_n58_volume_raw_rebuild_erase(const void *cookie,unsigned ce,unsigned bytes){
#ifdef VOLUME_RAW_WRITE_ENABLED
    uint32_t status=raw_write_current(cookie);if(status!=1u)return status;
    if(ce<1u||ce>3u||(bytes!=4224u&&bytes!=4314u))return 64;
    cache_valid=false;
    return raw_write_result(ln_n58_nand_erase_owned_block(ce,0,bytes,volume.raw));
#else
    (void)cookie;(void)ce;(void)bytes;return 64;
#endif
}
static unsigned volume_checkpoint_internal(uint32_t epoch,const struct ln_n58_wal_policy *p,const uint8_t *init,
    const struct ln_n58_recovery_pins *pins,struct ln_n58_wal_baseline_work *w,uint8_t *out,unsigned capacity,bool historical){
#if defined(LINNET_N58_FTL_AUDIT) && defined(LINNET_N58_FREE_AUDIT_CANDIDATE) && defined(LINNET_N58_WAL_BASELINE_CANDIDATE)
    if(!capacity||capacity>LN_N58_WAL_SNAPSHOT_MAX||!source_destination(out,capacity)||
       !source_destination(w,sizeof(*w))||!ln_n58_wal_policy_valid(p))return 0;
    const void *v[]={p,init,pins,w,out};const unsigned sizes[]={sizeof(*p),4096,sizeof(*pins),sizeof(*w),capacity};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!source_separate(v[a],sizes[a],v[b],sizes[b]))return 0;
    if(!ln_n58_context_validate(&p->context,init,p->init_sha256)||get32(init+20)!=LN_N58_CONTEXT_INIT)return 0;
    uint8_t evidence[1024],sha[32];struct ln_sha256 hash;
    if(banks!=4u||sbpages!=512u||p->context.recovery.blocks!=blocks||p->context.usable!=usable)return 0;
#ifdef INITIAL_REPLAY
    if(historical){
        if(!initial.complete||phase!=READY||epoch!=initial.epoch||epoch!=provenance_epoch||
           !same(init,initial.context,4096)||!initial_original())return 0;
        copy(evidence,initial.context+LN_N58_CONTEXT_ADMISSION_OFFSET,1024);
    }else
#else
    if(historical)return 0;
#endif
    if(!historical&&!ln_n58_volume_evidence(epoch,evidence))return 0;
    ln_sha256_init(&hash);ln_sha256_update(&hash,evidence,1024);ln_sha256_finish(&hash,sha);
    if(!same(sha,init+464,32))return 0;
    unsigned data_units=0;
    for(unsigned n=0;n<get32(init+60);n++)if(init[512+8u*n+5]==LN_N58_CONTEXT_DATA)data_units++;
    unsigned state_bytes=ln_n58_wal_state_bytes(data_units);
    if(!state_bytes)return 0;
    unsigned bitmap=(blocks+7u)/8u;
    const unsigned section_sizes[]={4096,4u*4112u,4u*(96u+bitmap),6u*(usable-23u),(4u+6u*512u)*nlogs,
        2u*(usable-23u),usable,2u*recovery.free_count,state_bytes,0,0,0};
    const unsigned entries[]={1,4,4,usable-23u,nlogs,usable-23u,usable,recovery.free_count,data_units,0,0,0};
    unsigned offsets[12],cursor=512;
    for(unsigned n=0;n<12;n++){offsets[n]=cursor;cursor=(cursor+section_sizes[n]+3u)&~3u;}
    if(cursor>LN_N58_WAL_SNAPSHOT_MAX-4u||cursor+4u>capacity)return 0;
    unsigned bytes=cursor+4u;
    for(unsigned n=0;n<bytes;n++)out[n]=255;
    const uint8_t magic[]={'L','N','N','4','W','B','S','1'};copy(out,magic,8);
    put32(out+8,1);put32(out+12,512);put32(out+16,bytes);
    const unsigned words[]={4,blocks,4096u+spare,usable,512,usable-23u,nlogs,recovery.free_count,
        control.commit_usn,control.commit_page,recovery.maximum,epoch,0};
    for(unsigned n=0;n<13;n++)put32(out+20+4u*n,words[n]);
    for(unsigned n=0;n<3;n++){
        out[72+2u*n]=(uint8_t)control.controls[n];out[73+2u*n]=(uint8_t)(control.controls[n]>>8);
    }
    for(unsigned n=0;n<4;n++)out[80+n]=(uint8_t)parity[n];
    copy(out+96,sha,32);copy(out+128,p->init_sha256,32);copy(out+160,p->context.recovery.installation_id,32);
    copy(out+192,p->context.recovery.mount_nonce,32);copy(out+224,p->context.recovery.image_sha256,32);
    copy(out+256,evidence+112,32);copy(out+288,init+176,32);
    for(unsigned n=0;n<12;n++){
        uint8_t *d=out+320+16u*n;put32(d,n+1u);put32(d+4,offsets[n]);put32(d+8,section_sizes[n]);put32(d+12,entries[n]);
    }
    copy(out+offsets[0],control_context,4096);
    for(unsigned ce=0;ce<4;ce++){
        uint8_t *d=out+offsets[1]+4112u*ce;
        copy(d,vfl_selected[ce].data,4096);copy(d+4096,vfl_selected[ce].metadata,10);put32(d+4106,vfl_selected[ce].first_row);
        d=out+offsets[2]+(96u+bitmap)*ce;put32(d,factory[ce].record_block);put32(d+4,factory_audit[ce].baseline_row);
        copy(d+8,factory[ce].header,56);copy(d+64,factory[ce].bitmap,bitmap);copy(d+64+bitmap,factory_audit[ce].digest,32);
    }
    for(unsigned n=0;n<usable-23u;n++){
        uint8_t *d=out+offsets[3]+6u*n;d[0]=(uint8_t)volume.base[n];d[1]=(uint8_t)(volume.base[n]>>8);put32(d+2,volume.sequence[n]);
        d=out+offsets[5]+2u*n;d[0]=(uint8_t)recovery.map[n];d[1]=(uint8_t)(recovery.map[n]>>8);
    }
    for(unsigned n=0;n<nlogs;n++){
        const struct log_block *log=volume.logs+n;uint8_t *d=out+offsets[4]+(4u+6u*512u)*n;
        d[0]=(uint8_t)log->block;d[1]=(uint8_t)(log->block>>8);d[2]=(uint8_t)log->logical;d[3]=(uint8_t)(log->logical>>8);
        for(unsigned j=0;j<512;j++){
            d[4+2u*j]=(uint8_t)log->offset[j];d[5+2u*j]=(uint8_t)(log->offset[j]>>8);put32(d+4+1024+4u*j,log->sequence[j]);
        }
    }
    copy(out+offsets[6],recovery.owner,usable);
    for(unsigned n=0;n<recovery.free_count;n++){
        uint8_t *d=out+offsets[7]+2u*n;d[0]=(uint8_t)recovery.free[n];d[1]=(uint8_t)(recovery.free[n]>>8);
    }
    static const uint8_t domain[]={'L','N','N','4','B','M','P','1'};
    struct ln_n58_wal_data_unit units[80];unsigned count=0;
    struct ln_n58_wal_state state={.sequence=recovery.maximum,.units=data_units,.unit=units};
    ln_sha256_init(&hash);ln_sha256_update(&hash,domain,8);ln_sha256_update(&hash,out,512);
    for(unsigned n=0;n<12;n++)if(n!=8u&&section_sizes[n])ln_sha256_update(&hash,out+offsets[n],section_sizes[n]);
    ln_sha256_finish(&hash,state.baseline_sha256);
    for(unsigned n=0;n<get32(init+60);n++){
        const uint8_t *u=init+512+8u*n;
        if(u[5]==LN_N58_CONTEXT_DATA)units[count++]=(struct ln_n58_wal_data_unit){
            .block=get16(u),.virtual_block=get16(u+2),.ce=u[4],.phase=LN_N58_WAL_DATA_ERASE};
    }
    if(count!=data_units||!ln_n58_wal_state_encode(p,pins,recovery.maximum,&state,out+offsets[8],state_bytes))return 0;
    put32(out+bytes-4u,ln_crc32(out,bytes-4u));
    struct ln_n58_wal_baseline decoded;
    if(!ln_n58_wal_baseline_decode(p,init,pins,out,bytes,w,&decoded))return 0;
#ifdef INITIAL_REPLAY
    if(historical){
        if(!initial.complete||epoch!=initial.epoch||phase!=READY||!initial_original()||
           !ln_n58_wal_baseline_original(&decoded,init))return 0;
        ln_sha256_init(&hash);ln_sha256_update(&hash,out,bytes);ln_sha256_finish(&hash,initial.checkpoint_sha256);
        initial.checkpoint=out;initial.checkpoint_bytes=bytes;initial.checkpoint_capacity=capacity;
        initial.reference_buffer=0;initial.reference_next=initial.reference_total=0;initial.reference_failed=initial.reference_complete=false;return bytes;
    }
#endif
    if(!ln_n58_volume_evidence(epoch,evidence))return 0;
    ln_sha256_init(&hash);ln_sha256_update(&hash,evidence,1024);ln_sha256_finish(&hash,sha);
    return same(sha,init+464,32)?bytes:0;
#else
    (void)epoch;(void)p;(void)init;(void)pins;(void)w;(void)out;(void)capacity;(void)historical;return 0;
#endif
}
unsigned ln_n58_volume_checkpoint(uint32_t epoch,const struct ln_n58_wal_policy *p,const uint8_t *init,
    const struct ln_n58_recovery_pins *pins,struct ln_n58_wal_baseline_work *w,uint8_t *out,unsigned capacity){
    return volume_checkpoint_internal(epoch,p,init,pins,w,out,capacity,false);
}
unsigned ln_n58_volume_initial_checkpoint(uint32_t epoch,const struct ln_n58_wal_policy *p,const uint8_t *init,
    const struct ln_n58_recovery_pins *pins,struct ln_n58_wal_baseline_work *w,uint8_t *out,unsigned capacity){
    return volume_checkpoint_internal(epoch,p,init,pins,w,out,capacity,true);
}
unsigned ln_n58_volume_initial_reference_count(uint32_t epoch){
#ifdef INITIAL_REPLAY
    if(!initial.complete||initial.released||initial.reference_failed||phase!=READY||
       epoch!=initial.epoch||epoch!=provenance_epoch||!initial.checkpoint||!initial.checkpoint_bytes||
       !initial_original()||!ln_n58_nand_dma_idle())return 0;
    return ln_n58_ftl_control_reference_count(&control);
#else
    (void)epoch;return 0;
#endif
}
bool ln_n58_volume_initial_reference_read(uint32_t epoch,unsigned index,uint8_t *out){
#ifdef INITIAL_REPLAY
    unsigned count=ln_n58_volume_initial_reference_count(epoch);uint32_t page;unsigned type,part;
    if(!count||index!=initial.reference_next||index>=count||!source_destination(out,4112)||
       !source_separate(out,4112,initial.checkpoint,initial.checkpoint_bytes)||
       !ln_n58_ftl_control_reference(&control,index,&page,&type,&part))return false;
    if(!index){
        initial.reference_buffer=out;initial.reference_total=count;ln_sha256_init(&initial.reference_hash);
    }else if(initial.reference_total!=count||out!=initial.reference_buffer+4112u*index)return false;
    cache_valid=false;
    for(unsigned pass=0;pass<2;pass++){
        if(virtual_read(page/sbpages,page%sbpages)!=1||!ln_n58_nand_dma_idle()||
           volume.raw[8]!=255u||volume.raw[9]!=type||get32(volume.raw+4)!=(0xffff0000u|part)||
           get32(volume.raw)<control.commit_usn||get32(volume.raw)-control.commit_usn>=0x80000000u){
            initial.reference_failed=true;return false;
        }
        if(!pass){copy(out,volume.data,4096);copy(out+4096,volume.raw,10);put32(out+4106,page);out[4110]=out[4111]=255;}
        else if(!same(out,volume.data,4096)||!same(out+4096,volume.raw,10)){
            initial.reference_failed=true;return false;
        }
    }
    if(!initial_original()){initial.reference_failed=true;return false;}
    ln_sha256_update(&initial.reference_hash,out,4112);initial.reference_next++;return true;
#else
    (void)epoch;(void)index;(void)out;return false;
#endif
}
unsigned ln_n58_volume_initial_references_finish(uint32_t epoch,const struct ln_n58_wal_policy *p,
    const uint8_t *init,const struct ln_n58_recovery_pins *pins,struct ln_n58_wal_baseline_work *w,
    uint8_t *scratch,unsigned capacity){
#ifdef INITIAL_REPLAY
    unsigned count=ln_n58_volume_initial_reference_count(epoch),old_bytes=initial.checkpoint_bytes;
    if(!count||initial.reference_next!=count||initial.reference_total!=count||
       !source_destination(scratch,capacity)||!source_destination(w,sizeof(*w))||
       !source_destination(p,sizeof(*p))||!source_destination(init,4096)||!source_destination(pins,sizeof(*pins))||
       !capacity||capacity>LN_N58_WAL_SNAPSHOT_MAX||
       !source_separate(scratch,capacity,initial.checkpoint,initial.checkpoint_capacity)||
       old_bytes<516u||old_bytes>capacity||count*4112u>capacity-old_bytes||
       initial.reference_buffer!=scratch+old_bytes-4u||
       old_bytes+count*4112u>initial.checkpoint_capacity)return 0;
    uint8_t before[32],actual[32],expected[32];struct ln_sha256 h;
    ln_sha256_init(&h);ln_sha256_update(&h,initial.checkpoint,old_bytes);ln_sha256_finish(&h,before);
    if(!same(before,initial.checkpoint_sha256,32))return 0;
    ln_sha256_init(&h);ln_sha256_update(&h,initial.reference_buffer,count*4112u);ln_sha256_finish(&h,actual);
    ln_sha256_finish(&initial.reference_hash,expected);initial.reference_failed=true;
    if(!same(actual,expected,32))return 0;
    struct ln_n58_wal_baseline v;
    if(!ln_n58_wal_baseline_decode(p,init,pins,initial.checkpoint,old_bytes,w,&v))return 0;
    unsigned bytes=ln_n58_wal_baseline_references(&v,pins,init,initial.reference_buffer,count,w,scratch,capacity);
    if(!bytes||!initial_original()||!ln_n58_nand_dma_idle())return 0;
    copy((uint8_t *)initial.checkpoint,scratch,bytes);
    ln_sha256_init(&h);ln_sha256_update(&h,initial.checkpoint,bytes);ln_sha256_finish(&h,initial.checkpoint_sha256);
    initial.checkpoint_bytes=bytes;initial.reference_complete=true;return bytes;
#else
    (void)epoch;(void)p;(void)init;(void)pins;(void)w;(void)scratch;(void)capacity;return 0;
#endif
}
static bool volume_initial_begin(struct ln_n58_wal_mount *m,unsigned mode){
#ifdef INITIAL_REPLAY
    bool rollback=mode==1u,closing=mode==2u,repair=mode==3u;
    if(initial.armed||phase!=OFF||!ln_n58_nand_dma_idle()||
       !source_destination(m,sizeof(*m))||
       !(rollback?ln_n58_wal_mount_initial_rollback(m,m->epoch):repair?ln_n58_wal_mount_initial_repair(m,m->epoch):
           ln_n58_wal_mount_original_replay(m,m->epoch))||
       !source_destination(m->init,4096)||!source_destination(m->root,sizeof(*m->root))||
       !source_destination(m->source,sizeof(*m->source)))return false;
    if(closing&&(!initial.mode||!initial.rollback_audit||!initial.released||initial.pool_epoch!=m->epoch||
       m->work->leases.result!=LN_N58_WAL_SCAN_EMPTY||m->root->latest_mask!=7u||
       m->root->latest_pristine_mask!=7u))return false;
    if(initial.mode&&(!initial.released||m->epoch<=initial.raw_epoch||
       !same(initial.context,m->init,4096)||
       !same((const uint8_t *)&initial.expected,(const uint8_t *)&m->root->latest.state,sizeof(initial.expected))))return false;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
    struct ln_n58_initial_quarantine_target suspect;
    int enrollment=ln_n58_initial_quarantine_candidate(&m->root->latest,&suspect);
    if(enrollment<0||(enrollment&&
       ln_n58_recovery_pins_protected(&m->work->pins,suspect.ce,suspect.physical_block*128u)))return false;
#endif
    for(unsigned n=0;n<get32(m->init+60);n++){
        const uint8_t *u=m->init+512+8u*n;
        if(ln_n58_recovery_pins_protected(&m->work->pins,u[4],get16(u)*128u))return false;
#ifdef LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE
        if(enrollment&&u[4]==suspect.ce&&get16(u)==suspect.physical_block)return false;
#endif
    }
    initial.policy=m->work->policy.context;initial.expected=m->root->latest.state;
    copy(initial.context,m->init,4096);initial.mode=true;initial.armed=true;
    initial.raw_epoch=m->epoch;initial.released=initial.complete=false;
    initial.rollback_audit=rollback||closing;initial.strict_pool=closing;
    initial.pool_epoch=closing?m->epoch:0;initial.close_epoch=0;
    initial.checkpoint=0;initial.checkpoint_bytes=0;
    if(!ln_n58_volume_raw_source_close(m->source)){initial.armed=false;return false;}
    ln_n58_volume_begin();
    return !initial.armed&&initial.epoch==provenance_epoch&&phase==SEED;
#else
    (void)m;(void)mode;return false;
#endif
}
bool ln_n58_volume_initial_begin(struct ln_n58_wal_mount *m){return volume_initial_begin(m,0);}
bool ln_n58_volume_initial_rollback_begin(struct ln_n58_wal_mount *m){return volume_initial_begin(m,1);}
bool ln_n58_volume_initial_close_begin(struct ln_n58_wal_mount *m){return volume_initial_begin(m,2);}
bool ln_n58_volume_initial_repair_begin(struct ln_n58_wal_mount *m){return volume_initial_begin(m,3);}
uint32_t ln_n58_volume_initial_epoch(void){
#ifdef INITIAL_REPLAY
    if(initial.mode&&initial.complete&&phase==READY&&initial.epoch==provenance_epoch&&ln_n58_nand_dma_idle())return initial.epoch;
#endif
    return 0;
}
bool ln_n58_volume_initial_release(uint32_t epoch,const uint8_t *baseline,unsigned bytes){
#ifdef INITIAL_REPLAY
    if(!initial.mode||!initial.complete||initial.released||phase!=READY||epoch!=initial.epoch||
       epoch!=provenance_epoch||!bytes||bytes>LN_N58_WAL_SNAPSHOT_MAX||
       baseline!=initial.checkpoint||bytes!=initial.checkpoint_bytes||!source_destination(baseline,bytes)||
       (initial.reference_buffer&&!initial.reference_complete)||!initial_original())return false;
    struct ln_sha256 h;uint8_t sha[32];ln_sha256_init(&h);ln_sha256_update(&h,baseline,bytes);ln_sha256_finish(&h,sha);
    if(!same(sha,initial.checkpoint_sha256,32)||!ln_n58_nand_dma_idle())return false;
    initial.complete=false;initial.released=true;cache_valid=false;phase=OFF;return true;
#else
    (void)epoch;(void)baseline;(void)bytes;return false;
#endif
}
#if defined(INITIAL_REPLAY) && defined(VOLUME_RAW_WRITE_ENABLED)
static bool initial_claim_current(uint32_t raw_epoch,const struct ln_n58_journal_root *root,const uint8_t *init){
    if(!source_destination(root,sizeof(*root))||!source_destination(init,4096)||
       !initial.mode||!initial.rollback_audit||!initial.released||initial.complete||initial.armed||
       phase!=OFF||!raw_source_owner||raw_source_unsafe||raw_write_failed||!ln_n58_nand_dma_idle()||
       initial.raw_epoch>=UINT32_MAX-1u||raw_epoch!=initial.raw_epoch+1u||
       !same((const uint8_t *)root,(const uint8_t *)&initial.expected,sizeof(*root))||
       !same(init,initial.context,4096)||!initial.checkpoint||!initial.checkpoint_bytes||!initial_original())return false;
    uint8_t sha[32];struct ln_sha256 h;ln_sha256_init(&h);
    ln_sha256_update(&h,initial.checkpoint,initial.checkpoint_bytes);ln_sha256_finish(&h,sha);
    return same(sha,initial.checkpoint_sha256,32);
}
#endif
bool ln_n58_volume_initial_pool_claim(uint32_t raw_epoch,const struct ln_n58_journal_root *root,const uint8_t *init){
#if defined(INITIAL_REPLAY) && defined(VOLUME_RAW_WRITE_ENABLED)
    if(initial.strict_pool||initial.pool_epoch||!initial_claim_current(raw_epoch,root,init))return false;
    initial.pool_epoch=raw_epoch;return true;
#else
    (void)raw_epoch;(void)root;(void)init;return false;
#endif
}
bool ln_n58_volume_initial_close_claim(uint32_t raw_epoch,const struct ln_n58_journal_root *root,const uint8_t *init){
#if defined(INITIAL_REPLAY) && defined(VOLUME_RAW_WRITE_ENABLED)
    if(!initial.strict_pool||initial.pool_epoch!=initial.raw_epoch||initial.close_epoch||
       !initial_claim_current(raw_epoch,root,init))return false;
    initial.close_epoch=raw_epoch;return true;
#else
    (void)raw_epoch;(void)root;(void)init;return false;
#endif
}
void ln_n58_volume_lookup(uint32_t lpn,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','M','A','P','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    unsigned selected=0xffff,page=0;uint32_t usn=0;
    uint32_t status=select_page(lpn,&selected,&page,&usn);
    put32(out+8,status);put32(out+12,lpn);put32(out+16,selected);put32(out+20,page);put32(out+24,usn);
    put32(out+28,phase==READY?(usable-23)<<sbshift:0);
    if(status==1){
        unsigned ce=page&(banks-1),physical;
        if(!resolve(ce,selected,&physical)){put32(out+8,68);return;}
        put32(out+32,ce);put32(out+36,(physical<<7)+(page>>bankshift));
    }
}
void ln_n58_volume_abort(void){
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
    if(relocation_reader)return;
#endif
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
    if(boot_program_owner&&boot_program_role==BOOT_OWNER_COMMISSION)return;
#endif
#ifdef INITIAL_REPLAY
    if(initial.mode){initial.complete=false;fail(27);return;}
#endif
    phase=OFF;error=0;cache_valid=false;
#ifdef LINNET_N58_FTL_AUDIT
    recovery.phase=0;
#ifdef LINNET_N58_FREE_AUDIT_CANDIDATE
    free_audit.phase=3;free_audit.error=5;
    for(unsigned n=0;n<4;n++){factory_audit[n].phase=3;factory_audit[n].error=8;}
#endif
    for(unsigned n=0;n<4;n++)factory_info[n].state=0;
#endif
}
void ln_n58_volume_status(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','V','O','L','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    put32(out+8,phase);put32(out+12,error);put32(out+16,banks);put32(out+20,usable);
    put32(out+24,sbpages);put32(out+28,endpoint);put32(out+32,nlogs);put32(out+36,log_index);
    put32(out+40,log_page);put32(out+44,last_hardware);put32(out+48,corrected_bits);
    put32(out+52,cache_valid?cache_page:0xffffffffu);put32(out+56,cache_sequence);
    put32(out+60,bank|(physical_block<<8));
}
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
#if !defined(LINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE) || !defined(LINNET_N58_ROOT_PREPARE_CANDIDATE) || !defined(LINNET_N58_FTL_AUDIT) || !defined(LINNET_N58_FREE_AUDIT_CANDIDATE)
#error "Relocation evidence requires remap-only Root preparation and complete legacy/FREE audits"
#endif
#include "initial_relocation_plan_native.inc"
#endif
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
#if !defined(LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE) || !defined(VOLUME_RAW_WRITE_ENABLED) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE)
#error "Commissioning requires its isolated native plan/writer role, without Root publication"
#endif
#include "initial_commission_native.inc"
#endif
