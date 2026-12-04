/* S5L8720 physical page writer. The native namespace or FTL caller owns
 * the destination and authorizes writes. */
#include "nand_write.h"
#include "boot/include/linnet_bytes.h"
#include "erased.h"
#include "storage_timing.h"
#include "native_wal_limits.h"
#include <stdbool.h>
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
struct ln_n58_storage_time ln_n58_program_profile_time;
#define LN_N58_DISK_WRITE_RUN 1
#include "native_wal_verify.h"
extern void ln_memory_copy(void *,const void *,uint32_t);
#endif
#ifdef LINNET_N58_BCH_FAST
#include "native_wal_media.h"
#include "boot/include/sha256.h"
#endif
#include "nand_policy.h"
#ifdef LINNET_N58_NATIVE_MMU
#include "hal/arm1176/state.h"
#include "hal/s5l8720/mmu_map.h"
#endif
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FMI(o) REG(0x38a00000u+(o))
extern bool ln_n58_nand_dma_idle(void);
extern bool ln_n58_nand_boot_dma_load(const uint8_t source[512]);
extern void ln_n58_nand_identify(uint8_t out[64]);
extern uint32_t ln_n58_nand_raw_window(unsigned,unsigned,uint8_t *);
static bool active;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
static struct ln_n58_nand_write_fault write_fault;
/* CPU scratch only. A tolerated metadata sample is never terminal evidence;
 * copy it without hashing so the existing resample timing has no hash work. */
static uint8_t metadata_first_raw[4352];
void ln_n58_nand_write_fault_begin(unsigned ce,uint32_t row,const uint8_t *source,unsigned bytes){
    write_fault=(struct ln_n58_nand_write_fault){.source=source,.ce=ce,.row=row,.bytes=bytes,
        .difference=UINT32_MAX,.first_difference=UINT32_MAX};
}
int ln_n58_nand_write_fault_snapshot(unsigned ce,uint32_t row,const uint8_t *source,unsigned bytes,
                                    struct ln_n58_nand_write_fault *out){
    if(!out||!write_fault.stage||write_fault.source!=source||write_fault.ce!=ce||
       write_fault.row!=row||write_fault.bytes!=bytes)return 0;
    *out=write_fault;return 1;
}
static uint32_t rejected85(unsigned ce,uint32_t row,const uint8_t *source,unsigned bytes,
                           const uint8_t expected[32],const uint8_t *raw,unsigned stage,unsigned pass){
    if(!write_fault.stage&&write_fault.source==source&&write_fault.ce==ce&&write_fault.row==row&&
       write_fault.bytes==bytes&&(bytes==4224u||bytes==4314u)){
        struct ln_sha256 sha;
        __builtin_memcpy(write_fault.expected_sha256,expected,32);
        ln_sha256_init(&sha);ln_sha256_update(&sha,source,bytes);ln_sha256_finish(&sha,write_fault.source_sha256);
        if(raw){
            ln_sha256_init(&sha);ln_sha256_update(&sha,raw,bytes);ln_sha256_finish(&sha,write_fault.raw_sha256);
            __builtin_memcpy(write_fault.metadata,raw,10);
            for(unsigned n=0;n<bytes;n++)if(raw[n]!=source[n]){
                write_fault.difference=n|((uint32_t)source[n]<<16)|((uint32_t)raw[n]<<24);break;
            }
        }
        if(write_fault.first_pass){
            ln_sha256_init(&sha);ln_sha256_update(&sha,metadata_first_raw,bytes);
            ln_sha256_finish(&sha,write_fault.first_raw_sha256);
        }
        write_fault.pass=pass;write_fault.stage=stage;
    }
    return 85;
}
#else
#define rejected85(ce,row,source,bytes,expected,raw,stage,pass) 85u
#endif
#ifdef LINNET_N58_BCH_FAST
/* CPU-only scratch, never a DMA allocation. Preserve the uncorrected mapper
 * readback for diagnostics; both independent reads are checked separately. */
static _Alignas(32) uint8_t data_readback[4352];
#ifdef LN_N58_DISK_WRITE_RUN
#define source_digest ln_n58_wal_encoded_digest
#define source_matches ln_n58_wal_matches
#else
static void source_digest(const uint8_t *p,unsigned bytes,uint8_t out[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,bytes);ln_sha256_finish(&h,out);
}
static bool source_matches(const uint8_t *p,unsigned bytes,const uint8_t expected[32]){
    uint8_t actual[32];source_digest(p,bytes,actual);
    for(unsigned n=0;n<32;n++)if(actual[n]!=expected[n])return false;return true;
}
#endif

#endif
static uint32_t word(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static bool ff(const uint8_t *p,unsigned bytes){return ln_n58_erased_bytes(p,bytes);}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
static bool dma_range(const uint8_t *p,unsigned bytes){
    uintptr_t address=(uintptr_t)p;
    if(address&31u)return false;
#ifdef LINNET_N58_NATIVE_MMU
    return ln_arm1176_runtime_ready()&&ln_n58_mmu_dma_range(address,bytes);
#else
    return address>=0x22000000u&&address<=0x22030000u-bytes;
#endif
}
static _Noreturn void uncertain(void){
    REG(0x3c800000u)=0x100000u;
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
    for(;;)__asm__ volatile("nop");
}
static bool wait(uint32_t bit){
    for(unsigned n=0;n<4000000u;n++)if(FMI(0x48)&bit){FMI(0x48)=bit;return true;}
    return false;
}
static bool command(uint8_t value){FMI(8)=value;return wait(2);}
static const struct ln_n58_nand_profile *profile(unsigned ce,unsigned bytes,uint32_t row){
    if(ce>=4u||(ce==0u&&row<128u)||(bytes!=4224u&&bytes!=4314u))return 0;
    if(!ln_n58_nand_dma_idle())uncertain();
    uint8_t ids[64],again[64];ln_n58_nand_identify(ids);
    if(!ln_n58_nand_dma_idle())uncertain();
    ln_n58_nand_identify(again);if(!ln_n58_nand_dma_idle())uncertain();
    for(unsigned n=0;n<64;n++)if(ids[n]!=again[n])return 0;
    for(unsigned bank=0;bank<4;bank++){
        if(word(ids+16*bank))uncertain();
        if(ff(ids+16*bank+4,12))return 0;
        for(unsigned n=0;n<12;n++)if(ids[16*bank+4+n]!=ids[4+n])return 0;
    }
    const struct ln_n58_nand_profile *found=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==word(ids+4)){
            if(found)return 0;found=ln_n58_nand_profiles+n;
        }
    if(!found||!found->backup_candidate||4096u+found->spare!=bytes||
       found->blocks>UINT32_MAX/128u||row>=found->blocks*128u)return 0;
    return found;
}
#ifdef LN_N58_DISK_WRITE_RUN
enum { merge_profile_pages=16u };
static struct { unsigned remaining,profile_slot,inverse_slot;uint32_t merge_epoch,merge_next; } run;
void ln_n58_nand_write_run(unsigned pages){
    run.remaining=pages>=2u&&pages<=LN_N58_WAL_RUN_PAGES?pages:0;
    run.profile_slot=0;run.inverse_slot=~0u;run.merge_epoch=run.merge_next=0;
}
static bool program_profile(unsigned ce,unsigned bytes,uint32_t row,bool data,const uint8_t *encoded){
    /* The soldered chips keep the initial double READID within one ATA write
     * or 16 sequential programs by the same closed-copy owner. */
    bool ordinary=data&&encoded[9]==0xb1u;
    uint32_t epoch;unsigned page;
    bool merge=data&&encoded[9]==0x41u&&ln_n58_wal_merge_program_order(ce,row,encoded,bytes,&epoch,&page);
    if(merge){
        if(!(page%merge_profile_pages)||run.merge_epoch!=epoch||run.merge_next!=page||
           run.remaining!=merge_profile_pages-page%merge_profile_pages)
            ln_n58_nand_write_run(merge_profile_pages-page%merge_profile_pages);
        run.merge_epoch=epoch;run.merge_next=page+1u;
    }else if(run.merge_epoch)ln_n58_nand_write_run(0);
    if((!ordinary&&!merge)||!run.remaining){
        ln_n58_nand_write_run(0);return profile(ce,bytes,row)!=0;
    }
    if(!ln_n58_nand_dma_idle())uncertain();
    const unsigned profiles=sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);
    if(run.remaining>LN_N58_WAL_RUN_PAGES||run.inverse_slot!=~run.profile_slot||run.profile_slot>profiles)return false;
    if(!run.profile_slot){
        const struct ln_n58_nand_profile *p=profile(ce,bytes,row);
        if(!p)return false;
        run.profile_slot=1u+(unsigned)(p-ln_n58_nand_profiles);run.inverse_slot=~run.profile_slot;
    }
    const struct ln_n58_nand_profile *p=ln_n58_nand_profiles+run.profile_slot-1u;
    run.remaining--;
    return ce<4u&&row>=128u&&p->backup_candidate&&bytes==4096u+p->spare&&p->blocks<=UINT32_MAX/128u&&row<p->blocks*128u;
}
#endif
static void read_raw(unsigned ce,uint32_t row,uint8_t *rx){
    if(!ln_n58_nand_dma_idle())uncertain();
    uint32_t result=ln_n58_nand_raw_window(ce,row,rx);
    /* The reader's generic failure includes command/status timeouts. DMA idle
     * alone cannot establish that such a NAND command finished. Keep the
     * caller's ownership and buffers quarantined through a reset. */
    if(result!=1||!ln_n58_nand_dma_idle())uncertain();
}
struct saved {uint32_t gates,p6,p7,p8;};
static struct saved begin(unsigned ce){
    if(!ln_n58_nand_dma_idle()||(FMI(0)&(1u<<24)))uncertain();
    struct saved s={REG(0x3c500048u),REG(0x3cf000c0u),REG(0x3cf000e0u),REG(0x3cf00100u)};
    REG(0x3c500048u)=s.gates&~((1u<<5)|(1u<<9));
    REG(0x3cf000c0u)=(s.p6&15u)|0x22222220u;REG(0x3cf000e0u)=0x22222222u;
    REG(0x3cf00100u)=(s.p8&0xff0000f0u)|0x00333302u;
    FMI(4)=0x1f0e0;FMI(0)=0x01077801u|(1u<<(ce+1));FMI(0x48)=UINT32_MAX;
    return s;
}
static void finish(struct saved s){
    if(!ln_n58_nand_dma_idle())uncertain();
    FMI(4)=0x20;FMI(0)=0x43800;FMI(0x48)=UINT32_MAX;
    REG(0x3cf000c0u)=s.p6;REG(0x3cf000e0u)=s.p7;REG(0x3cf00100u)=s.p8;
    REG(0x3c500048u)=s.gates;
}
static uint32_t completion(uint32_t *observed){
    FMI(0x14)=1;if(!command(0x70))uncertain();FMI(4)=0xca;
    if(!wait(0x800000u))uncertain();
    uint32_t status=FMI(0x4c);
    if(!(status&0x40u)||!ln_n58_nand_dma_idle())uncertain();
    if(observed)*observed=status;
    return status&1u?81u:1u;
}
static uint32_t write_page(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned bytes,unsigned parity,uint8_t *tx,uint8_t *rx,const uint8_t *bound){
    if(active||!dma_range(tx,512)||!dma_range(rx,4352)||
       !separate(encoded,bytes,tx,512)||!separate(encoded,bytes,rx,4352)||
       !separate(tx,512,rx,4352))return 64;
    if(bound&&(!separate(bound,32,encoded,bytes)||!separate(bound,32,tx,512)||
       !separate(bound,32,rx,4352)))return 64;
#ifndef LINNET_N58_BCH_FAST
    if(bound)return 64;
#endif
    bool data=parity!=0;
    if(data&&((bytes!=4224u&&bytes!=4314u)||(parity!=13u&&parity!=26u)||
       10u+8u*(512u+parity)>bytes||encoded[8]!=255u||(encoded[9]!=0xb1u&&encoded[9]!=0x41u)))return 64;
#ifdef LINNET_N58_BCH_FAST
    if(data&&(!separate(encoded,bytes,data_readback,sizeof(data_readback))||
       !separate(tx,512,data_readback,sizeof(data_readback))||
       !separate(rx,4352,data_readback,sizeof(data_readback))))return 64;
#else
    (void)data; /* Non-BCH writer profiles retain strict physical comparisons. */
#endif
    active=true;
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
    uint32_t profile_start=ln_time_us();
    bool admitted=program_profile(ce,bytes,row,data,encoded);
    ln_n58_storage_time_add(&ln_n58_program_profile_time,profile_start);
    if(!admitted){active=false;return 66;}
#else
    if(!profile(ce,bytes,row)){active=false;return 66;}
#endif
#ifdef LINNET_N58_BCH_FAST
    uint8_t expected_sha256[32];struct ln_sha256 uploaded;
    if(bound){
        for(unsigned n=0;n<32;n++)expected_sha256[n]=bound[n];
        if(!source_matches(encoded,bytes,expected_sha256)){active=false;return 64;}
        ln_sha256_init(&uploaded);
    }else source_digest(encoded,bytes,expected_sha256);
#endif
    unsigned samples=2u;
#ifdef LN_N58_DISK_WRITE_RUN
    if(data&&encoded[9]==0xb1u&&ln_n58_wal_has_data_readbacks(ce,row,encoded,bytes))samples=1u;
#endif
    for(unsigned pass=0;pass<samples;pass++){
#ifdef LN_N58_DISK_WRITE_RUN
        enum ln_n58_read_role previous=ln_n58_current_read_role;ln_n58_current_read_role=LN_N58_READ_BLANK;
#endif
        read_raw(ce,row,rx);
#ifdef LN_N58_DISK_WRITE_RUN
        ln_n58_current_read_role=previous;
#endif
#ifdef LN_N58_DISK_WRITE_RUN
        if(!ln_n58_wal_media_erased(rx,bytes)){active=false;return 64;}
#else
        if(!ff(rx,bytes)){active=false;return 64;}
#endif
    }
#ifdef LINNET_N58_BCH_FAST
    if(!source_matches(encoded,bytes,expected_sha256)){
        active=false;return rejected85(ce,row,encoded,bytes,expected_sha256,0,1u,0u);
    }
#endif
#ifdef LN_N58_DISK_WRITE_RUN
    uint32_t program_start=ln_time_us();
#endif
    struct saved saved=begin(ce);
    if(!command(0x80))uncertain();
    FMI(0xc)=row<<16;FMI(0x10)=row>>16;FMI(0x2c)=4;FMI(4)=1;
    if(!wait(4))uncertain();
    for(unsigned offset=0;offset<bytes;offset+=512){
        unsigned count=bytes-offset;if(count>512)count=512;
#ifdef LN_N58_DISK_WRITE_RUN
        ln_memory_copy(tx,encoded+offset,count);
        for(unsigned n=count;n<512u;n++)tx[n]=255;
#else
        for(unsigned n=0;n<512;n++)tx[n]=n<count?encoded[offset+n]:255;
#endif
        if(!ln_n58_nand_boot_dma_load(tx))uncertain();
#ifdef LINNET_N58_BCH_FAST
        if(bound)ln_sha256_update(&uploaded,tx,count);
#endif
        FMI(0x14)=256;FMI(0x30)=count-1u;FMI(4)=0xe4;if(!wait(8))uncertain();
    }
#ifdef LINNET_N58_BCH_FAST
    if(bound){
        uint8_t digest[32];ln_sha256_finish(&uploaded,digest);
        bool same=true;for(unsigned n=0;n<32;n++)if(digest[n]!=expected_sha256[n])same=false;
        if(!same||!source_matches(encoded,bytes,expected_sha256))uncertain();
    }
#endif
    if(!command(0x10))uncertain();
#ifdef LN_N58_DISK_WRITE_RUN
    uint32_t completion_status;
    uint32_t result=completion(&completion_status);
#else
    uint32_t result=completion(0);
#endif
    finish(saved);
#ifdef LN_N58_DISK_WRITE_RUN
    /* Preserve the status already read at program completion. This adds no
     * command, delay or readback and supplies no retry or write admission. */
    if(write_fault.source==encoded&&write_fault.ce==ce&&write_fault.row==row&&write_fault.bytes==bytes)
        write_fault.program_completion_status=completion_status;
#endif
#ifdef LN_N58_DISK_WRITE_RUN
    ln_n58_storage_time_add(&ln_n58_nand_program_time,program_start);
#endif
    if(result==1){
        unsigned pristine=0,mismatches=0;
        /* A completed raw read may be transiently wrong. Native metadata still
         * requires TWO CONSECUTIVE complete, uncorrected physical matches.
         * One known-idle mismatching sample may be discarded; a second refuses
         * the page. No corrected sample counts and NAND is never reprogrammed.
         * DATA retains its existing independently re-encoded BCH admission. */
        for(unsigned pass=0;pass<4u&&pristine<samples;pass++){
#ifdef LN_N58_DISK_WRITE_RUN
            enum ln_n58_read_role previous=ln_n58_current_read_role;ln_n58_current_read_role=LN_N58_READ_VERIFY;
#endif
            read_raw(ce,row,rx);
#ifdef LN_N58_DISK_WRITE_RUN
            ln_n58_current_read_role=previous;
#endif
#ifdef LINNET_N58_BCH_FAST
            if(!source_matches(encoded,bytes,expected_sha256)){
                result=rejected85(ce,row,encoded,bytes,expected_sha256,rx,2u,pass+1u);break;
            }
            if(data){
#ifdef LN_N58_DISK_WRITE_RUN
                if(source_matches(rx,bytes,expected_sha256)){pristine++;continue;}
                ln_memory_copy(data_readback,rx,bytes);
#else
                for(unsigned n=0;n<bytes;n++)data_readback[n]=rx[n];
#endif
                if(ln_n58_wal_media_data_readback(data_readback,encoded,bytes,parity)<0){
                    result=rejected85(ce,row,encoded,bytes,expected_sha256,rx,3u,pass+1u);break;
                }
                if(!source_matches(encoded,bytes,expected_sha256)){
                    result=rejected85(ce,row,encoded,bytes,expected_sha256,rx,4u,pass+1u);break;
                }
                pristine++;continue;
            }
#endif
            bool exact=ln_bytes_equal(rx,encoded,bytes)!=0;
#ifdef LN_N58_DISK_WRITE_RUN
            if(!data&&write_fault.source==encoded&&write_fault.ce==ce&&write_fault.row==row&&write_fault.bytes==bytes){
                write_fault.sample_mask|=1u<<(pass+(exact?0u:4u));
                if(!exact&&!write_fault.first_pass){
                    ln_memory_copy(metadata_first_raw,rx,bytes);write_fault.first_pass=pass+1u;
                    for(unsigned n=0;n<bytes;n++)if(rx[n]!=encoded[n]){
                        write_fault.first_difference=n|((uint32_t)encoded[n]<<16)|((uint32_t)rx[n]<<24);break;
                    }
                }
            }
#endif
            if(exact){pristine++;continue;}
#if defined(LINNET_N58_NATIVE_MMU) && defined(LINNET_N58_BCH_FAST)
            if(++mismatches>1u){result=rejected85(ce,row,encoded,bytes,expected_sha256,rx,5u,pass+1u);break;}
            pristine=0;
#else
            (void)mismatches;
#ifdef LINNET_N58_BCH_FAST
            result=rejected85(ce,row,encoded,bytes,expected_sha256,rx,5u,pass+1u);
#else
            result=85;
#endif
            break;
#endif
        }
        if(pristine!=samples){
#ifdef LINNET_N58_BCH_FAST
            if(result==1)result=rejected85(ce,row,encoded,bytes,expected_sha256,rx,6u,4u);
#else
            result=85;
#endif
        }
    }
    active=false;return result;
}
uint32_t ln_n58_nand_write_page(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned bytes,uint8_t *tx,uint8_t *rx){
    return write_page(ce,row,encoded,bytes,0u,tx,rx,0);
}
uint32_t ln_n58_nand_write_page_fenced(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned bytes,uint8_t *tx,uint8_t *rx,const uint8_t expected[32]){
    if(!expected)return 64;
    return write_page(ce,row,encoded,bytes,0u,tx,rx,expected);
}
uint32_t ln_n58_nand_write_page_data(unsigned ce,uint32_t row,const uint8_t *encoded,
    unsigned bytes,unsigned parity,uint8_t *tx,uint8_t *rx){
    if(!parity)return 64;
    return write_page(ce,row,encoded,bytes,parity,tx,rx,0);
}
uint32_t ln_n58_nand_erase_owned_block(unsigned ce,uint32_t block,unsigned bytes,uint8_t *rx){
#ifdef LN_N58_DISK_WRITE_RUN
    ln_n58_nand_write_run(0);
#endif
    if(active||!dma_range(rx,4352)||block>UINT32_MAX/128u)return 64;
    uint32_t row=block*128u;active=true;
    if(!profile(ce,bytes,row)){active=false;return 66;}
    struct saved saved=begin(ce);if(!command(0x60))uncertain();
    FMI(0xc)=row;FMI(0x10)=0;FMI(0x2c)=2;FMI(4)=1;
    if(!wait(4)||!command(0xd0))uncertain();
    uint32_t result=completion(0);finish(saved);
    if(result==1)for(unsigned page=0;page<128;page++)for(unsigned pass=0;pass<2;pass++){
        read_raw(ce,row+page,rx);
        if(!ff(rx,bytes)){active=false;return 83;}
    }
#ifdef LN_N58_DISK_WRITE_RUN
    if(result==1)ln_n58_wal_observe_erased_block(ce,block,bytes);
#endif
    active=false;return result;
}
