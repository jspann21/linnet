/* Original Linnet NAND boot-block maintenance. The default backup payload
 * restricts writes to block zero of secondary chip enables. The separately
 * identified LINNET_N58_BOOT_INSTALL build adds guarded primary transactions.
 * Register/protocol facts: published S5L8720 hardware stack in boot-route.toml.
 * This implementation uses sequential CPU-controlled DMA, not FMSS programs. */
#include <stdint.h>
#include <stdbool.h>
#include "sha256.h"
#include "bch.h"
#include "apple_image.h"
#include "nand_policy.h"
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
#include "services/state/store.h"
#include "linnet_boot.h"
#endif
#ifdef LINNET_N58_BOOT_INSTALL
#include "first_stage.h"
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
#include "installation.h"
#endif
#endif
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
#include "restored_cleanup.h"
#endif
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FMI(o) REG(0x38a00000u+(o))
extern void ln_n58_nand_identify(uint8_t out[64]);
extern uint32_t ln_n58_nand_raw_window(unsigned,unsigned,uint8_t *);
extern uint32_t ln_n58_nand_boot_read(unsigned,unsigned,uint8_t *);
extern bool ln_n58_nand_dma_idle(void);
extern bool ln_n58_nand_boot_dma_load(const uint8_t source[512]);
static uint8_t raw[4608] __attribute__((aligned(32)));
static uint8_t logical[4096] __attribute__((aligned(32)));
static uint8_t primary_raw[4608] __attribute__((aligned(32)));
#ifndef LINNET_N58_BOOT_SOURCE_PREFLIGHT
static uint8_t primary[1536] __attribute__((aligned(32)));
static const uint8_t apple_hash[32]=LINNET_APPLE_IMAGE_HASH;
#endif
static unsigned stride;
#ifndef LINNET_N58_BOOT_SOURCE_PREFLIGHT
static unsigned admitted_bank,next_page;
static bool admitted,blank,programming;
#endif
static _Noreturn void uncertain_dma(void);
static uint32_t get32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static unsigned get16(const uint8_t *p){return (unsigned)p[0]|((unsigned)p[1]<<8);}
static bool erased(const uint8_t *p,unsigned bytes){
    for(unsigned n=0;n<bytes;n++)if(p[n]!=255)return false;
    return true;
}
#ifdef LINNET_N58_BOOT_SOURCE_PREFLIGHT
static struct {
    struct ln_sha256 hash;
    uint32_t status,source,target,row,phase,page,image_rows;
    uint8_t digest[32];
#if defined(LINNET_N58_BOOT_PREFIX_PREPARE) || (defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP))
    struct ln_sha256 ownership_hash;
    unsigned target_classes;
#endif
#if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
    bool root_seen;
#endif
} source_probe;
#ifdef LINNET_N58_INITIAL_CLOSED_CLEANUP
#include "closed_root_restore.h"
static const uint8_t cleanup_frames[3][32]=LINNET_CLOSED_ROOT_FRAME_HASHES;
#endif
#if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
static struct {
    unsigned admitted,attempted,state,status,bank;
    uint8_t digest[3][32],active_digest[32];
} cleanup;
#endif
#ifdef LINNET_N58_INITIAL_CLOSED_CLEANUP
static bool cleanup_frame(unsigned ce,unsigned page,const uint8_t *data){
    if(ce<1u||ce>3u||page!=source_probe.image_rows)return false;
    struct ln_sha256 hash;uint8_t digest[32];ln_sha256_init(&hash);ln_sha256_update(&hash,data,1536);ln_sha256_finish(&hash,digest);
    for(unsigned n=0;n<32;n++)if(digest[n]!=cleanup_frames[ce-1u][n])return false;
    return true;
}
#endif
static void source_probe_status(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[8]={'L','N','N','4','S','R','C','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t values[6]={source_probe.status,source_probe.source,source_probe.target,
        source_probe.row,stride,source_probe.status==1?128u:source_probe.page};
    for(unsigned n=0;n<24;n++)out[8+n]=(uint8_t)(values[n/4]>>(8*(n%4)));
    if(source_probe.status==1)for(unsigned n=0;n<32;n++)out[32+n]=source_probe.digest[n];
}
#endif
static bool read_raw(unsigned bank,unsigned row){
#if defined(LINNET_N58_BOOT_SOURCE_PREFLIGHT) || defined(LINNET_N58_BOOT_PREFIX_RESTORE)
    if(!ln_n58_nand_dma_idle())uncertain_dma();
#endif
    uint32_t status=ln_n58_nand_raw_window(bank,row,raw);
#if defined(LINNET_N58_BOOT_SOURCE_PREFLIGHT) || defined(LINNET_N58_BOOT_PREFIX_RESTORE)
    if(status!=1||!ln_n58_nand_dma_idle())uncertain_dma();
#endif
    return status==1;
}
#ifndef LINNET_N58_BOOT_SOURCE_PREFLIGHT
static bool primary_authentic(void){
    if(ln_n58_nand_boot_read(0,0,primary)!=1)return false;
    static const uint8_t magic[]={'8','7','2','0','2','.','0',3};
    for(unsigned n=0;n<8;n++)if(primary[n]!=magic[n])return false;
    uint32_t bytes=get32(primary+16);
    if(!bytes||bytes>0x24c00)return false;
    bytes+=1536;
    struct ln_sha256 hash;uint8_t result[32];ln_sha256_init(&hash);
    for(unsigned page=0;bytes;page++){
        if(ln_n58_nand_boot_read(0,page,primary)!=1)return false;
        unsigned count=bytes>1536?1536:bytes;
        ln_sha256_update(&hash,primary,count);bytes-=count;
    }
    ln_sha256_finish(&hash,result);
    for(unsigned n=0;n<32;n++)if(result[n]!=apple_hash[n])return false;
    return true;
}
#endif
static bool context_valid(unsigned bank,unsigned row,unsigned blocks){
    if(row<128||row>=blocks*128u||!read_raw(bank,row)||raw[8]!=0||raw[9]!=0x80)return false;
    unsigned matches=0;
    for(unsigned parity=13;parity<=26;parity+=13){
        if(4096+10+8*parity>stride)continue;
        unsigned offset=10,sector;
        for(sector=0;sector<8;sector++){
            const uint8_t *data=raw+offset+parity;
            if(!ln_n58_bch_exact(data,raw,sector==0?10:0,raw+offset,parity))break;
            for(unsigned n=0;n<512;n++)logical[sector*512+n]=data[n];
            offset+=parity+512;
        }
        if(sector!=8)continue;
        uint32_t sum=0xaabbccdd,xor=0xaabbccdd;
        for(unsigned n=0;n<0x7f8;n+=4){uint32_t word=get32(logical+n);sum+=word;xor^=word;}
        if(sum!=get32(logical+0x7f8)||xor!=get32(logical+0x7fc))continue;
        if(get32(raw)!=get32(logical+4))continue;
        /* Backup supports this one-way VFL layout. */
        if(get32(logical+0x6da)!=0x10001)return false;
        unsigned pool=get16(logical+0x698),usable=get16(logical+0x696);
        if(!usable||pool<usable||pool>=blocks)return false;
        unsigned ring_index=get16(logical+0xc),used=get16(logical+0xe);
        if(ring_index>=4||used<8||used>128||(used&7u)||
           used!=((row%128u)&~7u)+8u||get16(logical+0x68e +2*ring_index)!=row/128u)return false;
        for(unsigned n=0;n<4;n++){
            unsigned block=get16(logical+0x68e +2*n);
            if(!block||block>=blocks)return false;
            for(unsigned m=0;m<n;m++)if(get16(logical+0x68e +2*m)==block)return false;
        }
        unsigned slots=blocks-pool;if(slots>820)return false;
        bool mapped=false;unsigned destination=blocks;
        for(unsigned n=0;n<slots;n++){
            unsigned value=get16(logical+0x26+2*n);
            if(value==0xfff0||value==0xffff)continue;
            if(value>=blocks)return false;
            for(unsigned m=0;m<n;m++)if(get16(logical+0x26+2*m)==value)return false;
            if(!value){mapped=true;destination=pool+n;}
        }
        if(mapped)for(unsigned n=0;n<slots;n++){
            unsigned value=get16(logical+0x26+2*n);
            if(value==destination||(value==0xffff&&pool+n==destination))return false;
        }
        if(mapped)matches++;
    }
    return matches==1;
}
static bool boot_decode(const uint8_t *encoded){
    for(unsigned chunk=0;chunk<3;chunk++){
        const uint8_t *p=encoded+538*chunk;
        if(!ln_n58_bch_exact(p+26,0,0,p,26))return false;
        for(unsigned n=0;n<512;n++)logical[chunk*512+n]=p[26+n];
    }
    return true;
}
#ifndef LINNET_N58_BOOT_SOURCE_PREFLIGHT
static bool matches_primary(unsigned page){
    if(ln_n58_nand_boot_read(0,page,primary)!=1)return false;
    for(unsigned n=0;n<1536;n++)if(logical[n]!=primary[n])return false;
    return true;
}
static const struct ln_n58_nand_profile *identify_profile(unsigned bank){
    if(bank==0||bank>=4)return 0;
    uint8_t ids[64] __attribute__((aligned(32)));ln_n58_nand_identify(ids);
    unsigned count=0;
    for(unsigned ce=0;ce<4;ce++){
        if(get32(ids+16*ce))return 0;
        if(erased(ids+16*ce+4,12))continue;
        if(ce!=count)return 0;
        if(ce)for(unsigned n=0;n<12;n++)if(ids[16*ce+4+n]!=ids[4+n])return 0;
        count++;
    }
    if((count!=2&&count!=4)||bank>=count)return 0;
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==get32(ids+4))profile=ln_n58_nand_profiles+n;
    return profile&&profile->backup_candidate?profile:0;
}
uint32_t ln_n58_backup_admit(unsigned bank,unsigned context_row){
    admitted=programming=false;
    const struct ln_n58_nand_profile *profile=identify_profile(bank);
    if(!profile)return 66;
    stride=4096+profile->spare;
    if(!primary_authentic())return 67;
    if(!context_valid(bank,context_row,profile->blocks))return 68;
    bool empty=true;
    for(unsigned page=0;page<128;page++){
        if(!read_raw(bank,page))return 69;
        if(erased(raw,stride))continue;
        empty=false;
        /* The primary has just authenticated through the hardware BCH reader.
         * Compare its complete physical page instead of decoding every
         * populated backup page in software inside one USB request. */
        if(ln_n58_nand_raw_window(0,page,primary_raw)!=1)return 70;
        for(unsigned n=0;n<stride;n++)if(raw[n]!=primary_raw[n])return 70;
    }
    admitted_bank=bank;admitted=true;blank=empty;programming=empty;next_page=0;
    return empty?1:2;
}
#endif
#ifdef LINNET_N58_BOOT_SOURCE_PREFLIGHT
/* Source-aware recovery inventory. The standalone preflight role is read-only;
 * the isolated initial-CLOSED cleanup role consumes all three native inventory
 * admissions before a secondary erase. A host hash is never ownership proof.
 * The caller discovers the newest context through a fresh complete VFL scan;
 * this check revalidates its selected physical context and block-zero exclusion.
 * Root4's initial namespace needs four identical CEs; other populations are
 * explicitly unsupported here even though the legacy reader supports two. */
void ln_n58_boot_source_preflight(unsigned source,unsigned target,unsigned row,uint8_t out[64]){
#if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
    if(cleanup.state==4u){source_probe.status=72;source_probe_status(out);return;}
    if(target>=1u&&target<=3u)cleanup.admitted&=~(1u<<(target-1u));else cleanup.admitted=0;
#endif
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
    extern bool ln_n58_boot_prefix_active(void);
    if(ln_n58_boot_prefix_active()){source_probe_status(out);return;}
#endif
    stride=0;
    source_probe.source=source;source_probe.target=target;source_probe.row=row;
    source_probe.phase=source_probe.page=source_probe.image_rows=0;
    uint32_t status=64;uint8_t ids[64],again[64];
#if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
    if(source!=0u||!target||target>=4u)goto done;
#else
    if(!source||source>=4||!target||target>=4||source==target)goto done;
#endif
    if(!ln_n58_nand_dma_idle())uncertain_dma();
    ln_n58_nand_identify(ids);if(!ln_n58_nand_dma_idle())uncertain_dma();
    ln_n58_nand_identify(again);if(!ln_n58_nand_dma_idle())uncertain_dma();
    for(unsigned n=0;n<64;n++)if(ids[n]!=again[n]){status=66;goto done;}
    for(unsigned ce=0;ce<4;ce++){
        if(get32(ids+16*ce))uncertain_dma();
        if(erased(ids+16*ce+4,12)){status=66;goto done;}
        for(unsigned n=0;n<12;n++)if(ids[16*ce+4+n]!=ids[4+n]){status=66;goto done;}
    }
    const struct ln_n58_nand_profile *profile=0;
    for(unsigned n=0;n<sizeof(ln_n58_nand_profiles)/sizeof(ln_n58_nand_profiles[0]);n++)
        if(ln_n58_nand_profiles[n].id==get32(ids+4)){
            if(profile){status=66;goto done;}profile=ln_n58_nand_profiles+n;
        }
    if(!profile||!profile->backup_candidate){status=66;goto done;}
    stride=4096+profile->spare;
    if(!context_valid(target,row,profile->blocks)){status=68;goto done;}
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
    if(!ln_n58_restored_binding(get32(ids+4),stride,target,row)){status=73;goto done;}
    ln_sha256_init(&source_probe.ownership_hash);source_probe.target_classes=12;source_probe.root_seen=false;
#endif
    ln_sha256_init(&source_probe.hash);source_probe.phase=1;status=2;
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
    ln_sha256_init(&source_probe.ownership_hash);source_probe.target_classes=3;
#endif
#ifdef LINNET_N58_INITIAL_CLOSED_CLEANUP
    ln_sha256_init(&source_probe.ownership_hash);source_probe.target_classes=14;source_probe.root_seen=false;
#endif
done:
    source_probe.status=status;source_probe_status(out);
}
/* Each poll performs at most one full physical read. Source and destination
 * double reads, BCH and complete hashes remain mandatory; no transfer timeout
 * or partially checked source can report a successful result. */
void ln_n58_boot_source_poll(uint8_t out[64]){
    if(source_probe.status!=2){source_probe_status(out);return;}
    unsigned phase=source_probe.phase,page=source_probe.page;
    if(phase<1||phase>4||page>=128)uncertain_dma();
    unsigned bank=phase<=2?source_probe.source:source_probe.target;
    if(!read_raw(bank,page))uncertain_dma();
    if(phase==1||phase==3){
        for(unsigned n=0;n<stride;n++)primary_raw[n]=raw[n];
        source_probe.phase=phase+1;source_probe_status(out);return;
    }
    for(unsigned n=0;n<stride;n++)if(raw[n]!=primary_raw[n]){
        source_probe.status=70;source_probe_status(out);return;
    }
    if(phase==2){
        bool blank=erased(raw,stride);
        if(blank){
#if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
            source_probe.status=67;source_probe_status(out);return;
#endif
            /* Root4 preparation leaves physical FF after the authenticated
             * Apple prefix. Hash the canonical logical zero tail while
             * requiring every complete physical tail page to be FF. A blank
             * page inside the image, or any Root/unknown tail, is refused. */
            if(!source_probe.image_rows||page<source_probe.image_rows){
                source_probe.status=67;source_probe_status(out);return;
            }
            for(unsigned n=0;n<1536;n++)logical[n]=0;
        }else{
            if(!boot_decode(raw)||!erased(raw+1614,stride-1614)){
                source_probe.status=67;source_probe_status(out);return;
            }
            if(!page){
                static const uint8_t magic[8]={'8','7','2','0','2','.','0',3};
                for(unsigned n=0;n<8;n++)if(logical[n]!=magic[n]){
                    source_probe.status=67;source_probe_status(out);return;
                }
                uint32_t bytes=get32(logical+16);
                if(!bytes||bytes>0x24c00u){source_probe.status=67;source_probe_status(out);return;}
                source_probe.image_rows=(bytes+3071u)/1536u;
                if(source_probe.image_rows>128u){source_probe.status=67;source_probe_status(out);return;}
            }
        }
        ln_sha256_update(&source_probe.hash,logical,1536);
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
        ln_sha256_update(&source_probe.ownership_hash,raw,stride);
#endif
    }else{
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
        bool blank=erased(raw,stride);
        int decoded=blank?0:boot_decode(raw);
        if(blank)for(unsigned n=0;n<1536;n++)logical[n]=0;
        if(!blank){
            uint32_t generation=0,length=0;
            bool settings=decoded&&erased(raw+1614,stride-1614)&&
                ln_state_decode(logical,&generation,&length)&&length>=36u&&
                get32(logical+28)==0x54544553u&&get16(logical+32)==length-36u&&
                ln_crc32(logical+28,length-4u)==get32(logical+28+length-4u);
            for(unsigned n=512;settings&&n<1536;n++)if(logical[n])settings=false;
            if(!settings)source_probe.target_classes&=~1u;
        }
        if(!decoded||(!blank&&!erased(raw+1614,stride-1614)))source_probe.target_classes&=~2u;
        ln_sha256_update(&source_probe.ownership_hash,logical,1536);
        if(!source_probe.target_classes){source_probe.status=71;source_probe_status(out);return;}
#endif
#ifdef LINNET_N58_INITIAL_CLOSED_CLEANUP
        bool blank=erased(raw,stride),decoded=blank?false:boot_decode(raw);
        if(blank){
            for(unsigned n=0;n<1536;n++)logical[n]=0;
            if(page<source_probe.image_rows)source_probe.target_classes&=~10u;
        }else{
            source_probe.target_classes&=~4u;
            if(!decoded||!erased(raw+1614,stride-1614))source_probe.target_classes&=~10u;
            else if(page>=source_probe.image_rows){
                if(cleanup_frame(bank,page,logical)){
                    source_probe.root_seen=true;source_probe.target_classes&=~2u;
                    for(unsigned n=0;n<1536;n++)logical[n]=0;
                }else source_probe.target_classes&=~8u;
            }
        }
        ln_sha256_update(&source_probe.ownership_hash,logical,1536);
        if(!source_probe.target_classes){source_probe.status=71;source_probe_status(out);return;}
#endif
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
        bool blank=erased(raw,stride),decoded=blank?false:boot_decode(raw);
        if(blank){
            for(unsigned n=0;n<1536;n++)logical[n]=0;
            if(page<source_probe.image_rows)source_probe.target_classes&=~8u;
        }else{
            source_probe.target_classes&=~4u;
            if(!decoded||!erased(raw+1614,stride-1614))source_probe.target_classes&=~8u;
            else if(page>=source_probe.image_rows){
                if(!ln_n58_restored_frame(bank,logical))source_probe.target_classes&=~8u;
                if(logical[4]=='J'&&logical[5]=='P')source_probe.root_seen=true;
                for(unsigned n=0;n<1536;n++)logical[n]=0;
            }
        }
        ln_sha256_update(&source_probe.ownership_hash,logical,1536);
        if(!source_probe.target_classes){source_probe.status=71;source_probe_status(out);return;}
#endif
        ln_sha256_update(&source_probe.hash,raw,stride);
    }
    source_probe.page++;
    if(source_probe.page==128){
        ln_sha256_finish(&source_probe.hash,source_probe.digest);
        if(phase==2){
            static const uint8_t expected[32]=LINNET_APPLE_BOOT_BLOCK_HASH;
            for(unsigned n=0;n<32;n++)if(source_probe.digest[n]!=expected[n]){
                source_probe.status=67;source_probe_status(out);return;
            }
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
            uint8_t physical[32];ln_sha256_finish(&source_probe.ownership_hash,physical);
            if(!ln_n58_restored_digest(0,physical)){source_probe.status=67;source_probe_status(out);return;}
            ln_sha256_init(&source_probe.ownership_hash);
#endif
            ln_sha256_init(&source_probe.hash);source_probe.page=0;source_probe.phase=3;
        }else{
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
            uint8_t owned[32];static const uint8_t apple[32]=LINNET_APPLE_BOOT_BLOCK_HASH;
            ln_sha256_finish(&source_probe.ownership_hash,owned);
            for(unsigned n=0;n<32;n++)if(owned[n]!=apple[n])source_probe.target_classes&=~2u;
            if(!source_probe.target_classes){source_probe.status=71;source_probe_status(out);return;}
#endif
#ifdef LINNET_N58_INITIAL_CLOSED_CLEANUP
            uint8_t owned[32];static const uint8_t apple[32]=LINNET_APPLE_BOOT_BLOCK_HASH;
            ln_sha256_finish(&source_probe.ownership_hash,owned);
            for(unsigned n=0;n<32;n++)if(owned[n]!=apple[n])source_probe.target_classes&=~10u;
            if(!source_probe.root_seen)source_probe.target_classes&=~8u;
            if(!source_probe.target_classes){source_probe.status=71;source_probe_status(out);return;}
            unsigned member=source_probe.target-1u;
            for(unsigned n=0;n<32;n++)cleanup.digest[member][n]=source_probe.digest[n];
            cleanup.admitted|=1u<<member;
#endif
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
            uint8_t owned[32];static const uint8_t apple[32]=LINNET_APPLE_BOOT_BLOCK_HASH;
            ln_sha256_finish(&source_probe.ownership_hash,owned);
            for(unsigned n=0;n<32;n++)if(owned[n]!=apple[n])source_probe.target_classes&=~8u;
            if(!source_probe.root_seen||!ln_n58_restored_digest(source_probe.target,source_probe.digest))source_probe.target_classes&=~8u;
            if(!source_probe.target_classes){source_probe.status=71;source_probe_status(out);return;}
            unsigned member=source_probe.target-1u;
            for(unsigned n=0;n<32;n++)cleanup.digest[member][n]=source_probe.digest[n];
            cleanup.admitted|=1u<<member;
#endif
            source_probe.status=1;
        }
    }else source_probe.phase=phase-1;
    source_probe_status(out);
}
#endif
#if !defined(LINNET_N58_BOOT_SOURCE_PREFLIGHT) || defined(LINNET_N58_BOOT_PREFIX_PREPARE) || (defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP))
static bool wait(uint32_t bit){
    for(unsigned n=0;n<4000000;n++)if(FMI(0x48)&bit){FMI(0x48)=bit;return true;}
    return false;
}
static bool command(uint8_t value){FMI(8)=value;return wait(2);}
struct saved_bus {uint32_t gates,p6,p7,p8;};
#endif
static _Noreturn void uncertain_dma(void){
    /* Do not return to a transport that may overwrite the DMA source. Only a
     * full hardware reset ends uncertain controller ownership. The host's
     * durable transaction must resume from fresh admission and readback. */
    REG(0x3c800000u)=0x100000u;
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
    for(;;)__asm__ volatile("nop");
}
#if !defined(LINNET_N58_BOOT_SOURCE_PREFLIGHT) || defined(LINNET_N58_BOOT_PREFIX_PREPARE) || (defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP))
static struct saved_bus begin(unsigned bank){
    if(!ln_n58_nand_dma_idle())uncertain_dma();
    struct saved_bus saved={REG(0x3c500048u),REG(0x3cf000c0u),REG(0x3cf000e0u),REG(0x3cf00100u)};
    REG(0x3c500048u)=saved.gates&~((1u<<5)|(1u<<9));
    if(FMI(0)&(1u<<24))uncertain_dma();
    REG(0x3cf000c0u)=(saved.p6&15u)|0x22222220u;
    REG(0x3cf000e0u)=0x22222222u;
    REG(0x3cf00100u)=(saved.p8&0xff0000f0u)|0x00333302u;
    FMI(4)=0x1f0e0;FMI(0)=0x01077801u|(1u<<(bank+1));FMI(0x48)=UINT32_MAX;
    return saved;
}
static void finish(struct saved_bus saved){
    if(!ln_n58_nand_dma_idle())uncertain_dma();
    FMI(4)=0x20;FMI(0)=0x43800;FMI(0x48)=UINT32_MAX;
    REG(0x3cf000c0u)=saved.p6;REG(0x3cf000e0u)=saved.p7;REG(0x3cf00100u)=saved.p8;
    REG(0x3c500048u)=saved.gates;
}
static uint32_t completion(void){
    FMI(0x14)=1;if(!command(0x70))uncertain_dma();
    FMI(4)=0xca;
    /* A ready value can belong to the previous operation. Require the same
     * fresh status-match event as the qualified native settings publisher. */
    if(!wait(0x800000u))uncertain_dma();
    uint32_t status=FMI(0x4c);
    if(!(status&0x40u)||!ln_n58_nand_dma_idle())uncertain_dma();
    return status&1u?81u:1u;
}
static uint32_t erase_boot_block(unsigned bank){
    struct saved_bus saved=begin(bank);uint32_t status=80;
    if(!command(0x60))uncertain_dma();
    FMI(0xc)=0;FMI(0x10)=0;FMI(0x2c)=2;FMI(4)=1;
    if(!wait(4)||!command(0xd0))uncertain_dma();
    status=completion();
    finish(saved);
    if(status!=1)return status;
    for(unsigned page=0;page<128;page++)if(!read_raw(bank,page)||!erased(raw,stride))return 83;
    return 1;
}
#if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
uint32_t ln_n58_boot_cleanup_begin(unsigned bank,const uint8_t expected[32]){
    if(!expected||bank<1u||bank>3u||cleanup.state==4u||cleanup.admitted!=7u||
       source_probe.status!=1u||source_probe.source!=0u||source_probe.target!=bank)return 64;
    for(unsigned n=0;n<32;n++)if(expected[n]!=source_probe.digest[n]||
        expected[n]!=cleanup.digest[bank-1u][n])return 65;
    bool empty=(source_probe.target_classes&4u)!=0;
    if(!empty&&(cleanup.attempted&(1u<<bank)))return 64;
    /* Every member was natively classified in this lifetime. Consume ALL
     * admissions before the erase; another bank needs a fresh all3 inventory.
     * The only source is the complete canonical original Apple PRIMARY and
     * this mode has no program or primary-erase entrypoint. */
    cleanup.admitted=0;source_probe.status=0;cleanup.bank=bank;cleanup.state=2;
    /* Retain the exact native preimage independently of subsequent probes.
     * A host that loses the erase acknowledgement must observe this operation,
     * not infer completion from a bank number or repeat a destructive request. */
    for(unsigned n=0;n<32;n++)cleanup.active_digest[n]=expected[n];
    if(empty){cleanup.state=3;return cleanup.status=1;}
    cleanup.attempted|=1u<<bank;cleanup.status=erase_boot_block(bank);
    cleanup.state=cleanup.status==1u?3u:4u;return cleanup.status;
}
void ln_n58_boot_cleanup_status(uint8_t out[64]){
#ifdef LINNET_N58_RESTORED_APPLE_CLEANUP
    const uint8_t magic[8]={'L','N','N','4','C','L','R','3'};
#else
    const uint8_t magic[8]={'L','N','N','4','C','L','R','2'};
#endif
    for(unsigned n=0;n<64;n++)out[n]=0;
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t values[]={cleanup.state,cleanup.status,cleanup.bank,cleanup.attempted,
        cleanup.admitted,source_probe.target_classes};
    for(unsigned n=0;n<24;n++)out[8+n]=(uint8_t)(values[n/4]>>(8*(n%4)));
    for(unsigned n=0;n<32;n++)out[32+n]=cleanup.active_digest[n];
}
#endif
#ifndef LINNET_N58_BOOT_SOURCE_PREFLIGHT
uint32_t ln_n58_backup_erase(unsigned bank){
    if(!admitted||bank!=admitted_bank||bank==0||bank>=4)return 64;
    programming=false;
    if(!primary_authentic())return 67;
    uint32_t status=erase_boot_block(bank);
    if(status==1){blank=programming=true;next_page=0;}
    return status;
}
#endif
#if !defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) && !defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
static uint32_t program_encoded(unsigned bank,unsigned page,const uint8_t *encoded){
    struct saved_bus saved=begin(bank);uint32_t status=80;
    if(!command(0x80))uncertain_dma();
    FMI(0xc)=page<<16;FMI(0x10)=0;FMI(0x2c)=4;FMI(4)=1;
    if(!wait(4))uncertain_dma();
    for(unsigned offset=0;offset<1614;offset+=512){
        if(!ln_n58_nand_boot_dma_load(encoded+offset))uncertain_dma();
        FMI(0x14)=256;FMI(0x30)=offset==1536?77:511;FMI(4)=0xe4;
        if(!wait(8))uncertain_dma();
    }
    if(!command(0x10))uncertain_dma();
    status=completion();
    finish(saved);
    if(status!=1)return status;
    if(!read_raw(bank,page))return 84;
    for(unsigned n=0;n<1614;n++)if(raw[n]!=encoded[n])return 85;
    if(!erased(raw+1614,stride-1614))return 86;
    return 1;
}
#endif
#ifndef LINNET_N58_BOOT_SOURCE_PREFLIGHT
uint32_t ln_n58_backup_program(unsigned bank,unsigned page,const uint8_t *encoded){
    if(!admitted||!blank||!programming||bank!=admitted_bank||bank==0||bank>=4||
       page!=next_page||page>=128||((uintptr_t)encoded&31u))return 64;
    if(!boot_decode(encoded)||!matches_primary(page))return 71;
    programming=false;
    uint32_t status=program_encoded(bank,page,encoded);
    if(status==1){next_page++;programming=next_page<128;}
    return status;
}
#endif
#endif
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
static struct {uint32_t state,status,source,target,rows,next;} prefix;
void ln_n58_boot_prefix_status(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[8]={'L','N','N','4','P','F','X','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[6]={prefix.state,prefix.status,prefix.source,prefix.target,prefix.rows,prefix.next};
    for(unsigned n=0;n<24;n++)out[8+n]=(uint8_t)(words[n/4]>>(8*(n%4)));
}
/* One separately compiled, secondary-only prefix transaction per RAM
 * lifetime. Expected is the exact full preimage that the host has durably
 * backed up, not an arbitrary desired image or physical program buffer.
 * Fresh native preflight must authenticate the SOURCE and double-read the
 * entire excluded TARGET first. No primary writes or Root publication exist.
 * The host must complete independent full physical readback before treating
 * the copied prefix as a recovery replica. */
uint32_t ln_n58_boot_prefix_begin(const uint8_t expected[32]){
    if(prefix.state||source_probe.status!=1||!source_probe.target_classes||source_probe.page!=128||
       !source_probe.source||!source_probe.target||source_probe.source==source_probe.target)return 64;
    for(unsigned n=0;n<32;n++)if(expected[n]!=source_probe.digest[n])return 65;
    if(!read_raw(source_probe.source,0))uncertain_dma();
    if(!boot_decode(raw))return 67;
    uint32_t bytes=get32(logical+16);
    if(!bytes||bytes>0x24c00u)return 67;
    prefix.rows=(1536u+bytes+1535u)/1536u;
    if(prefix.rows<2||prefix.rows>128)return 67;
    prefix.source=source_probe.source;prefix.target=source_probe.target;
    prefix.state=1;source_probe.status=0; /* Consume before the first erase. */
    prefix.status=erase_boot_block(prefix.target);
    prefix.state=prefix.status==1?2u:4u;return prefix.status;
}
uint32_t ln_n58_boot_prefix_page(unsigned page){
    if(prefix.state!=2||page!=prefix.next||page>=prefix.rows)return 64;
    if(!read_raw(prefix.source,page))uncertain_dma();
    for(unsigned n=0;n<stride;n++)primary_raw[n]=raw[n];
    if(!read_raw(prefix.source,page))uncertain_dma();
    for(unsigned n=0;n<stride;n++)if(raw[n]!=primary_raw[n]){prefix.state=4;return prefix.status=70;}
    if(!boot_decode(raw)||!erased(raw+1614,stride-1614)){prefix.state=4;return prefix.status=67;}
    for(unsigned pass=0;pass<2;pass++){
        if(!read_raw(prefix.target,page))uncertain_dma();
        if(!erased(raw,stride)){prefix.state=4;return prefix.status=65;}
    }
    /* A failed/uncertain program is never retried, even if it left FF. */
    prefix.state=4;prefix.next++;
    prefix.status=program_encoded(prefix.target,page,primary_raw);
    if(prefix.status==1)prefix.state=prefix.next==prefix.rows?3u:2u;
    return prefix.status;
}
bool ln_n58_boot_prefix_active(void){return prefix.state!=0;}
#endif

#ifdef LINNET_N58_BOOT_INSTALL
/* Primary transactions are compiled only into the separately identified
 * install/recovery payload. Its staged image is pinned to this Linnet build.
 * A sparse in-SRAM representation retains the exact fixed authenticated IMG1
 * while keeping the complete candidate below the existing 64 KiB RAM bound. */
static uint8_t boot_encoded[2048] __attribute__((aligned(32)));
static const uint8_t original_block_hash[32]=LINNET_APPLE_BOOT_BLOCK_HASH;
static const uint8_t candidate_image_hash[32]=LINNET_STAGE_IMAGE_HASH;
static const uint8_t candidate_packed_hash[32]=LINNET_STAGE_PACKED_HASH;
#ifndef LINNET_STAGE_INSTALLATION_TEMPLATE
static const uint8_t candidate_block_hash[32]=LINNET_STAGE_BLOCK_HASH;
#else
static const uint8_t installation_template[256]=LINNET_STAGE_INSTALLATION_TEMPLATE;
static uint8_t active_packed_hash[32],active_block_hash[32];
_Static_assert(LINNET_STAGE_INSTALLATION_OFFSET+256u<=LINNET_STAGE_PREFIX_BYTES,"Binding exceeds packed prefix");
_Static_assert(LINNET_STAGE_INSTALLATION_IMAGE_OFFSET==LINNET_STAGE_INSTALLATION_OFFSET,"Binding image/packed positions differ");
static bool binding_matches(const uint8_t *packed){
    const uint8_t *data=packed+LINNET_STAGE_INSTALLATION_OFFSET;
    struct ln_n58_installation value;
    if(!ln_n58_installation_decode(data,true,&value))return false;
    for(unsigned n=0;n<256;n++)if(!((n>=32u&&n<64u)||n>=252u)&&data[n]!=installation_template[n])return false;
    return true;
}
static void packed_digest(const uint8_t *packed,uint8_t result[32]){
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,packed,LINNET_STAGE_PACKED_BYTES);
    ln_sha256_finish(&hash,result);
}
#endif
static unsigned source_bank,source_context,transaction_page,transaction_state;
static uint32_t transaction_status,last_hardware_status;
static bool source_admitted;
static uint8_t last_page_hash[32];
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
#include "guarded_replace.h"
static const uint8_t guarded_previous_block_hash[32]=LINNET_GUARDED_PREVIOUS_BLOCK_HASH;
static uint32_t guarded_context_rows[4],guarded_context_mask,closed_root_seen;
static bool guarded_attempted;
#endif
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
static unsigned source_image_rows;
#ifdef LINNET_N58_INITIAL_CLOSED_ROOT_RESTORE
#include "closed_root_restore.h"
static const uint8_t closed_root_frame_hashes[3][32]=LINNET_CLOSED_ROOT_FRAME_HASHES;
static bool initial_closed_root_page(unsigned bank,unsigned page,const uint8_t *data){
    if(bank<1u||bank>3u||page!=source_image_rows)return false;
    struct ln_sha256 hash;uint8_t digest[32];ln_sha256_init(&hash);ln_sha256_update(&hash,data,1536);ln_sha256_finish(&hash,digest);
    for(unsigned n=0;n<32;n++)if(digest[n]!=closed_root_frame_hashes[bank-1u][n])return false;
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
    closed_root_seen|=1u<<(bank-1u);
#endif
    return true;
}
#endif
static bool prefix_restore_population(void){
    uint8_t ids[64];if(!ln_n58_nand_dma_idle())uncertain_dma();
    ln_n58_nand_identify(ids);if(!ln_n58_nand_dma_idle())uncertain_dma();
    for(unsigned ce=0;ce<4;ce++){
        if(get32(ids+16u*ce))uncertain_dma();
        if(erased(ids+16u*ce+4,12))return false;
        for(unsigned n=0;n<12;n++)if(ids[16u*ce+4+n]!=ids[4+n])return false;
    }
    return true;
}
static bool source_boot_read(unsigned bank,unsigned page,uint8_t *out){
    if(!ln_n58_nand_dma_idle())uncertain_dma();
    uint32_t status=ln_n58_nand_boot_read(bank,page,out);
    if(!ln_n58_nand_dma_idle())uncertain_dma();
    return status==1;
}
/* Only the authenticated image is copied. Tail FF is converted into the
 * original canonical logical zero pages, with freshly generated Boot-BCH.
 * Root/unknown nonzero tail data is never copied or silently discarded. */
static bool apple_source_page(unsigned bank,unsigned page,uint8_t *out){
    if(!source_image_rows||page>=128u)return false;
    if(page>=source_image_rows){
        if(!read_raw(bank,page))return false;
        if(erased(raw,stride)){for(unsigned n=0;n<1536;n++)out[n]=0;return true;}
    }
    if(!source_boot_read(bank,page,out))return false;
#ifdef LINNET_N58_INITIAL_CLOSED_ROOT_RESTORE
    if(page>=source_image_rows&&initial_closed_root_page(bank,page,out)){
        for(unsigned n=0;n<1536;n++)out[n]=0;return true;
    }
#endif
    if(page>=source_image_rows)for(unsigned n=0;n<1536;n++)if(out[n])return false;
    return true;
}
static bool apple_source_matches(unsigned bank){
    source_image_rows=0;
    if(!source_boot_read(bank,0,primary))return false;
    static const uint8_t magic[8]={'8','7','2','0','2','.','0',3};
    for(unsigned n=0;n<8;n++)if(primary[n]!=magic[n])return false;
    uint32_t bytes=get32(primary+16);if(!bytes||bytes>0x24c00u)return false;
    source_image_rows=(bytes+3071u)/1536u;if(source_image_rows>128u)return false;
    struct ln_sha256 hash;uint8_t result[32];ln_sha256_init(&hash);
    for(unsigned page=0;page<128;page++){
        if(!apple_source_page(bank,page,primary))return false;
        ln_sha256_update(&hash,primary,1536);
    }
    ln_sha256_finish(&hash,result);
    for(unsigned n=0;n<32;n++)if(result[n]!=original_block_hash[n])return false;
    return true;
}
static bool secondary_tails_legacy_only(void){
    if(!source_image_rows)return false;
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
    closed_root_seen=0;
#endif
    /* This private v1 restore is not a Root4/WAL dissolution operation.
     * Refuse any Root/unknown nonzero tail on ANY recovery member. Root-aware
     * uninstall must first qualify its separate close/cleanup transaction. */
    for(unsigned bank=1;bank<4;bank++)for(unsigned page=source_image_rows;page<128;page++){
        if(!read_raw(bank,page))return false;
        if(erased(raw,stride))continue;
        if(!source_boot_read(bank,page,primary))return false;
#ifdef LINNET_N58_INITIAL_CLOSED_ROOT_RESTORE
        if(initial_closed_root_page(bank,page,primary))continue;
#endif
        for(unsigned n=0;n<1536;n++)if(primary[n])return false;
    }
    return true;
}
#endif
static bool equal_hash(const uint8_t actual[32],const uint8_t expected[32]){
    unsigned different=0;for(unsigned n=0;n<32;n++)different|=actual[n]^expected[n];
    return different==0;
}
static bool logical_block_matches(unsigned bank,const uint8_t expected[32]){
    struct ln_sha256 hash;uint8_t result[32];ln_sha256_init(&hash);
    for(unsigned page=0;page<128;page++){
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
        if(!source_boot_read(bank,page,primary))return false;
#else
        if(ln_n58_nand_boot_read(bank,page,primary)!=1)return false;
#endif
        ln_sha256_update(&hash,primary,1536);
    }
    ln_sha256_finish(&hash,result);return equal_hash(result,expected);
}
static uint8_t image_byte(const uint8_t *packed,uint32_t offset){
    if(offset<LINNET_STAGE_PREFIX_BYTES)return packed[offset];
    if(offset>=LINNET_STAGE_CERT_OFFSET&&offset<LINNET_STAGE_IMAGE_BYTES)
        return packed[LINNET_STAGE_PREFIX_BYTES+offset-LINNET_STAGE_CERT_OFFSET];
    return 0;
}
static bool packed_matches(const uint8_t *packed){
    struct ln_sha256 hash;uint8_t result[32];ln_sha256_init(&hash);
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
    if(!binding_matches(packed))return false;
    ln_sha256_update(&hash,packed,LINNET_STAGE_INSTALLATION_OFFSET);
    ln_sha256_update(&hash,installation_template,256);
    ln_sha256_update(&hash,packed+LINNET_STAGE_INSTALLATION_OFFSET+256u,
        LINNET_STAGE_PACKED_BYTES-LINNET_STAGE_INSTALLATION_OFFSET-256u);
#else
    ln_sha256_update(&hash,packed,LINNET_STAGE_PACKED_BYTES);ln_sha256_finish(&hash,result);
#endif
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
    ln_sha256_finish(&hash,result);
#endif
    return equal_hash(result,candidate_packed_hash);
}
static bool image_matches(const uint8_t *packed){
    if(!packed_matches(packed))return false;
    struct ln_sha256 hash;uint8_t result[32];ln_sha256_init(&hash);
    for(unsigned offset=0;offset<LINNET_STAGE_IMAGE_BYTES;){
        unsigned bytes=LINNET_STAGE_IMAGE_BYTES-offset;if(bytes>1536)bytes=1536;
        for(unsigned n=0;n<bytes;n++){
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
            unsigned where=offset+n;
            logical[n]=where>=LINNET_STAGE_INSTALLATION_IMAGE_OFFSET&&where-LINNET_STAGE_INSTALLATION_IMAGE_OFFSET<256u?
                installation_template[where-LINNET_STAGE_INSTALLATION_IMAGE_OFFSET]:image_byte(packed,where);
#else
            logical[n]=image_byte(packed,offset+n);
#endif
        }
        ln_sha256_update(&hash,logical,bytes);offset+=bytes;
    }
    ln_sha256_finish(&hash,result);return equal_hash(result,candidate_image_hash);
}
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
/* Canonical validation permits only identity/CRC binding. Latch the EXACT
 * bound artifact before the first erase, so even another valid identity cannot
 * be substituted between pages. Final readback covers the exact bound block. */
static void latch_install_image(const uint8_t *packed){
    packed_digest(packed,active_packed_hash);
    struct ln_sha256 hash;ln_sha256_init(&hash);
    for(unsigned offset=0;offset<128u*1536u;offset+=1536u){
        for(unsigned n=0;n<1536u;n++)logical[n]=offset+n<LINNET_STAGE_IMAGE_BYTES?image_byte(packed,offset+n):0;
        ln_sha256_update(&hash,logical,1536);
    }
    ln_sha256_finish(&hash,active_block_hash);
}
static bool active_packed_matches(const uint8_t *packed){
    uint8_t result[32];packed_digest(packed,result);return equal_hash(result,active_packed_hash);
}
#endif
uint32_t ln_n58_boot_image_check(const uint8_t *packed,unsigned bytes){
    return bytes==LINNET_STAGE_PACKED_BYTES&&image_matches(packed)?1:91;
}
uint32_t ln_n58_boot_source_admit(unsigned bank,unsigned context_row){
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
    if(guarded_attempted)return 64;
    guarded_context_mask=0;
#endif
    source_admitted=false;transaction_state=0;transaction_page=0;
    const struct ln_n58_nand_profile *profile=identify_profile(bank);
    if(!profile)return transaction_status=66;
    stride=4096+profile->spare;
    if(!context_valid(bank,context_row,profile->blocks))return transaction_status=68;
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
    if(!prefix_restore_population())return transaction_status=66;
    if(!apple_source_matches(bank)||!secondary_tails_legacy_only())return transaction_status=90;
#else
    if(!logical_block_matches(bank,original_block_hash))return transaction_status=90;
#endif
    source_bank=bank;source_context=context_row;source_admitted=true;
    return transaction_status=1;
}
static bool source_ready(void){
    const struct ln_n58_nand_profile *profile=identify_profile(source_bank);
    return source_admitted&&profile&&
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
        prefix_restore_population()&&
#endif
        context_valid(source_bank,source_context,profile->blocks)&&
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
        apple_source_matches(source_bank)&&secondary_tails_legacy_only();
#else
        logical_block_matches(source_bank,original_block_hash);
#endif
}
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
/* The host supplies freshly discovered selectors, not context contents or
 * status. Each admission and the final barrier reread native VFL evidence. */
uint32_t ln_n58_boot_guarded_context(unsigned bank,unsigned row){
    if(!source_admitted||guarded_attempted||bank>=4u||transaction_state)return 64;
    const struct ln_n58_nand_profile *profile=identify_profile(bank?bank:1u);
    if(!profile||!prefix_restore_population())return 66;
    if(!context_valid(bank,row,profile->blocks))return 68;
    guarded_context_rows[bank]=row;guarded_context_mask|=1u<<bank;return 1;
}
static bool guarded_contexts_ready(void){
    if(guarded_context_mask!=15u||closed_root_seen!=7u)return false;
    for(unsigned bank=0;bank<4;bank++){
        const struct ln_n58_nand_profile *profile=identify_profile(bank?bank:1u);
        if(!profile||!context_valid(bank,guarded_context_rows[bank],profile->blocks))return false;
    }
    return true;
}
#endif
uint32_t ln_n58_boot_begin_install(const uint8_t *packed,unsigned bytes){
    if(!source_admitted||bytes!=LINNET_STAGE_PACKED_BYTES||!image_matches(packed))return transaction_status=91;
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
    if(guarded_attempted)return transaction_status=64;
    if(!source_ready()||!guarded_contexts_ready()||!logical_block_matches(0,guarded_previous_block_hash))return transaction_status=90;
    guarded_attempted=true;
#else
    if(!source_ready()||!logical_block_matches(0,original_block_hash))return transaction_status=90;
#endif
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
    latch_install_image(packed);
#endif
    transaction_state=5;transaction_page=0;
    last_hardware_status=erase_boot_block(0);
    if(last_hardware_status!=1)return transaction_status=last_hardware_status;
    transaction_state=1;return transaction_status=1;
}
uint32_t ln_n58_boot_begin_restore(void){
    if(!source_admitted||!source_ready())return transaction_status=90;
    transaction_state=5;transaction_page=0;
    last_hardware_status=erase_boot_block(0);
    if(last_hardware_status!=1)return transaction_status=last_hardware_status;
    transaction_state=2;return transaction_status=1;
}
static void encode_transaction_page(void){
    for(unsigned n=0;n<sizeof(boot_encoded);n++)boot_encoded[n]=255;
    for(unsigned chunk=0;chunk<3;chunk++){
        ln_n58_boot_ecc(logical+chunk*512,boot_encoded+chunk*538);
        for(unsigned n=0;n<512;n++)boot_encoded[chunk*538+26+n]=logical[chunk*512+n];
    }
}
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
/* Produce the EXACT physical restore bytes before primary erasure. Windows
 * can independently read back all128 pages and compare the authenticated
 * original encoder/backup. Transaction programming uses the same decoder and
 * encoder, not a second preview implementation. This command never writes. */
uint32_t ln_n58_boot_restore_preview(unsigned page,uint8_t out[4352]){
    if(!source_admitted||transaction_state||page>=128u)return 64;
    if(!apple_source_page(source_bank,page,logical))return 92;
    encode_transaction_page();
    for(unsigned n=0;n<4352;n++)out[n]=n<1614?boot_encoded[n]:255;
    return 1;
}
#endif
uint32_t ln_n58_boot_transaction_page(unsigned page,const uint8_t *packed){
    if((transaction_state!=1&&transaction_state!=2)||page!=transaction_page||page>=128)return transaction_status=64;
    if(transaction_state==1){
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
        if(!active_packed_matches(packed)){transaction_state=5;return transaction_status=91;}
#else
        if(!packed_matches(packed)){transaction_state=5;return transaction_status=91;}
#endif
        for(unsigned n=0;n<1536;n++)logical[n]=image_byte(packed,page*1536+n);
    }
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
    else if(!apple_source_page(source_bank,page,logical)){
#else
    else if(ln_n58_nand_boot_read(source_bank,page,logical)!=1){
#endif
        transaction_state=5;return transaction_status=92;
    }
    encode_transaction_page();
    last_hardware_status=program_encoded(0,page,boot_encoded);
    if(last_hardware_status!=1){transaction_state=5;return transaction_status=last_hardware_status;}
    struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update(&hash,raw,stride);ln_sha256_finish(&hash,last_page_hash);
    transaction_page++;
    if(transaction_page==128){
        bool restoring=transaction_state==2;
        const uint8_t *expected=original_block_hash;
#ifdef LINNET_STAGE_INSTALLATION_TEMPLATE
        if(!restoring)expected=active_block_hash;
#else
        if(!restoring)expected=candidate_block_hash;
#endif
        if(!logical_block_matches(0,expected)){
            transaction_state=5;return transaction_status=93;
        }
        transaction_state=restoring?4:3;
    }
    return transaction_status=1;
}
void ln_n58_boot_transaction_status(uint8_t out[64]){
    uint32_t words[4]={transaction_status,transaction_page,transaction_state,
                       transaction_page?transaction_page-1:UINT32_MAX};
    for(unsigned n=0;n<16;n++)out[n]=(uint8_t)(words[n/4]>>(8*(n%4)));
    for(unsigned n=0;n<32;n++)out[16+n]=last_page_hash[n];
    for(unsigned n=0;n<4;n++)out[48+n]=(uint8_t)(last_hardware_status>>(8*n));
    for(unsigned n=52;n<64;n++)out[n]=0;
}
#endif
