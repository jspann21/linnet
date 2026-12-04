/* Read-only FMI identification. Register sequence derived from the S5L8720
 * BootROM and checked against the public FMI hardware descriptions.
 * No program, erase, feature-setting, or FTL-writing command exists here. */
#include <stdint.h>
#include <stdbool.h>
#include "storage_timing.h"
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
extern void ln_memory_copy(void *,const void *,uint32_t);
#endif
#ifdef LINNET_N58_NATIVE_MMU
#include "hal/arm1176/state.h"
#include "hal/s5l8720/mmu_map.h"
static bool dma_range(const void *data,uint32_t bytes){
    return !((uintptr_t)data&31u)&&ln_arm1176_runtime_ready()&&
        ln_n58_mmu_dma_range((uintptr_t)data,bytes);
}
#endif
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define FMI(o) REG(0x38a00000u+(o))
/* FMI DCOUNT=7 always transfers512 bytes. The raw window's final flash
 * fetch is256 bytes; isolate that DMA in its own full-sized allocation. */
#ifdef LINNET_N58_NATIVE_MMU
static _Alignas(32) uint8_t raw_tail[512] __attribute__((section(".dram.volume")));
#else
static _Alignas(32) uint8_t raw_tail[512];
#endif
bool ln_n58_nand_dma_idle(void);
#ifdef LINNET_N58_RAW_READ_PROBE
static uint32_t raw_timing=0x43000u,raw_ctrl_start,raw_ctrl_dma,raw_transfers,raw_result;
bool ln_n58_raw_read_timing_set(unsigned profile){
    if(profile>1u||!ln_n58_nand_dma_idle())return false;
    raw_timing=profile?0x77000u:0x43000u;return true;
}
void ln_n58_raw_read_probe_status(uint32_t out[8]);
#endif
static bool dma_unfinished;
static uint32_t dma_completed,dma_faults,dma_address,dma_bytes,dma_status;
static void dma_barrier(void){
    uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
}
static bool wait(uint32_t bit){
    for(unsigned n=0;n<2000000u;n++)if(FMI(0x48)&bit){
        if(bit==(1u<<20))dma_status=FMI(0x48);
        FMI(0x48)=bit;return true;
    }
    return false;
}
bool ln_n58_nand_dma_idle(void){return !dma_unfinished;}
void ln_n58_nand_dma_status(uint32_t out[8]){
    if(!out)return;
    const uint32_t values[]={dma_unfinished,dma_completed,dma_faults,dma_address,dma_bytes,dma_status,0,0};
    for(unsigned n=0;n<8;n++)out[n]=values[n];
}
static bool dma_transfer(uint32_t trigger,uint32_t bytes){
    if(dma_unfinished)return false;
    dma_address=FMI(0x34);dma_bytes=bytes;dma_unfinished=true;
    dma_barrier();FMI(4)=trigger;
    if(!wait(1u<<20)){dma_faults++;return false;}
    dma_barrier();dma_unfinished=false;dma_completed++;return true;
}
#if defined(LINNET_N58_BOOT_BACKUP) || defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE) || defined(LINNET_N58_NAND_WRITE_CANDIDATE)
/* The separately admitted boot-block maintenance owner loads one complete
 * controller buffer at a time. Keep its DMA in the same ownership ledger as
 * reads: a timeout cannot make this source buffer reusable. This primitive
 * sends no NAND command and is absent from read-only/native OS builds. */
bool ln_n58_nand_boot_dma_load(const uint8_t source[512]){
    uintptr_t address=(uintptr_t)source;
    if(dma_unfinished||(address&31u))return false;
#if defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE) || (defined(LINNET_N58_NAND_WRITE_CANDIDATE) && defined(LINNET_N58_NATIVE_MMU))
    if(!dma_range(source,512))return false;
#else
    if(address<0x22000000u||address>0x22030000u-512u)return false;
#endif
    FMI(0x34)=(uint32_t)address;FMI(0x38)=7;FMI(0x28)=0;
    FMI(0x14)=1;FMI(0x18)=1;FMI(0x30)=511;
    return dma_transfer(0x2e0,512);
}
#endif
static bool inherited_dma(void){
    if(!(FMI(0)&(1u<<24)))return false;
    dma_unfinished=true;dma_faults++;dma_status=FMI(0x48);return true;
}
static bool command(unsigned bank,uint8_t value){
    FMI(0x14)=1u<<bank;FMI(8)=value;return wait(2);
}
static void put32(uint8_t *out,uint32_t value){for(unsigned n=0;n<4;n++)out[n]=(uint8_t)(value>>(8*n));}

/* Exercise only the controller's internal SRAM and DMA. No NAND command is
 * issued, no chip enable is selected, and the flash is never programmed. */
uint32_t ln_n58_fmi_buffer_roundtrip(const uint8_t *source,uint8_t *destination){
#ifdef LINNET_N58_NATIVE_MMU
    if(!dma_range(source,512)||!dma_range(destination,512))return 6;
#endif
    if(dma_unfinished||((uintptr_t)source&31u)||((uintptr_t)destination&31u))return 6;
    uint32_t clocks=REG(0x3c500048u),result=5;
    REG(0x3c500048u)=clocks&~((1u<<5)|(1u<<9));
    if(inherited_dma()){REG(0x3c500048u)=clocks;return 6;}
    FMI(4)=0x1f0e0;
#ifdef LINNET_N58_BOOT_SETTINGS_CANDIDATE
    /* Exercise the exact buffer-load primitive and boot timing profile that
     * a later, separately qualified page writer will use. No CE or NAND
     * command is selected by this controller-only transfer. */
    FMI(0)=0x01077801u;FMI(0x48)=UINT32_MAX;
    if(!ln_n58_nand_boot_dma_load(source))goto done;
#else
    FMI(0)=0x01043801u;FMI(0x48)=UINT32_MAX;
    FMI(0x28)=0;FMI(0x34)=(uint32_t)(uintptr_t)source;FMI(0x38)=7;
    FMI(0x14)=1;FMI(0x18)=1;FMI(0x30)=511;
    if(!dma_transfer(0x2e0,512))goto done;
#endif
    dma_barrier();FMI(0x34)=(uint32_t)(uintptr_t)destination;
    FMI(0x14)=256;if(!dma_transfer(0x1a0,512))goto done;
    dma_barrier();result=1;
done:
    FMI(0)=0x43800;FMI(0x48)=UINT32_MAX;
    REG(0x3c500048u)=clocks;
    return result;
}

void ln_n58_nand_identify(uint8_t out[64]){
    if(dma_unfinished){
        for(unsigned n=0;n<64;n++)out[n]=255;
        for(unsigned bank=0;bank<4;bank++)put32(out+bank*16,6);return;
    }
    uint32_t clocks=REG(0x3c500048u),pins6=REG(0x3cf000c0u),
        pins7=REG(0x3cf000e0u),pins8=REG(0x3cf00100u);
    REG(0x3c500048u)=clocks&~((1u<<5)|(1u<<9));
    if(inherited_dma()){
        REG(0x3c500048u)=clocks;
        for(unsigned n=0;n<64;n++)out[n]=255;
        for(unsigned bank=0;bank<4;bank++)put32(out+bank*16,6);return;
    }
    REG(0x3cf000c0u)=(pins6&15u)|0x22222220u;
    REG(0x3cf000e0u)=0x22222222u;
    REG(0x3cf00100u)=(pins8&0xff0000f0u)|0x00333302u;
    for(unsigned bank=0;bank<4;bank++){
        uint32_t status=1;
        FMI(4)=0x1f0e0;FMI(0)=0x43801u|0x800u|(1u<<(bank+1));FMI(0x48)=UINT32_MAX;
        if(!command(bank,0xff))goto done;
        for(volatile unsigned delay=0;delay<10000;delay++){}
        status=2;
        if(!command(bank,0x90))goto done;
        FMI(0x14)=1u<<bank;FMI(0x2c)=0;FMI(0xc)=0;FMI(0x10)=0;FMI(4)=0xe1;
        status=3;if(!wait(4))goto done;
        FMI(0x48)=8;FMI(0x30)=11;FMI(0x14)=1;FMI(0x24)=0;FMI(4)=0x22;
        status=4;if(!wait(8))goto done;
        /* Drain the controller's internal buffer through its PIO port. Reading
         * the port before arming this transfer only yields stale FIFO words. */
        FMI(0)|=1u<<25;FMI(0x14)=256;FMI(4)=0x1e0;
        for(unsigned word=0;word<3;word++)put32(out+bank*16+4+word*4,FMI(0x80));
        FMI(0)&=~(1u<<25);
        status=0;
done:
        put32(out+bank*16,status);
    }
    /* Quiesce exactly as the boot/raw read paths do: clear chip enables and
     * pending status before gating the FMI clock after PIO identification. */
    FMI(0)=0x43800u;FMI(0x48)=UINT32_MAX;
    REG(0x3cf000c0u)=pins6;REG(0x3cf000e0u)=pins7;REG(0x3cf00100u)=pins8;
    REG(0x3c500048u)=clocks;
}

/* BootROM's three 512-byte boot chunks, with its BCH layout. This is NOT a
 * general NAND page/FTL reader. Every controller and ECC wait is bounded. */
uint32_t ln_n58_nand_boot_read(unsigned bank,unsigned page,uint8_t *out){
#ifdef LINNET_N58_NATIVE_MMU
    if(!dma_range(out,1536))return 6;
#endif
    if(dma_unfinished||bank>=4||page>=256||((uintptr_t)out&31u))return 6;
    uint32_t clocks=REG(0x3c500048u),pins6=REG(0x3cf000c0u),
        pins7=REG(0x3cf000e0u),pins8=REG(0x3cf00100u),result=5;
    REG(0x3c500048u)=clocks&~((1u<<5)|(1u<<9));
    if(inherited_dma()){REG(0x3c500048u)=clocks;return 6;}
    REG(0x3cf000c0u)=(pins6&15u)|0x22222220u;
    REG(0x3cf000e0u)=0x22222222u;
    REG(0x3cf00100u)=(pins8&0xff0000f0u)|0x00333302u;
    FMI(4)=0x1f0e0;FMI(0)=0x43801u|0x800u|(1u<<(bank+1));FMI(0x48)=UINT32_MAX;
    if(!command(bank,0))goto done;
    FMI(0x2c)=4;FMI(0xc)=page<<16;FMI(0x10)=page>>16;FMI(4)=0xe1;
    if(!wait(4)||!command(bank,0x30))goto done;
    FMI(4)=0x1000e0;
    if(!command(bank,0x70))goto done;
    FMI(4)=0x2a;if(!wait(0x800000))goto done;
    FMI(0x14)=0;FMI(4)=0xe0;
    if(!command(bank,0))goto done;
    FMI(0x810)=0x7f;
    uint32_t bad=0,blank=0;
    for(unsigned chunk=0;chunk<3;chunk++){
        FMI(0x30)=25;FMI(0x14)=16;FMI(0x24)=0;FMI(4)=0x32;
        if(!wait(8))goto done;
        FMI(0x30)=511;FMI(0x14)=1;FMI(0x24)=0;FMI(4)=0x22;
        if(!wait(8))goto done;
        if(FMI(0x48)&(1u<<27)){
            FMI(0x1c)=0;FMI(0x810)=0x7f;FMI(0x804)=5;
            bool complete=false;
            for(unsigned n=0;n<2000000;n++)if(FMI(0x810)&4){complete=true;break;}
            if(!complete)goto done;
            bad|=FMI(0x80c)&1;blank|=FMI(0x810)&64;FMI(0x810)=5;
        }
        FMI(0x34)=(uint32_t)(uintptr_t)(out+chunk*512);FMI(0x38)=7;
        dma_barrier();
        FMI(0)=(FMI(0)&~1024u)|(1u<<24)|1;FMI(0x14)=256;
        if(!dma_transfer(0x1a0,512))goto done;
    }
    dma_barrier();result=blank?0:(bad?3:1);
done:
    FMI(0)=0x43800;FMI(0x48)=UINT32_MAX;FMI(0x810)=0x7f;
    REG(0x3cf000c0u)=pins6;REG(0x3cf000e0u)=pins7;REG(0x3cf00100u)=pins8;
    REG(0x3c500048u)=clocks;
    return result;
}

/* A bounded, uncorrected column window for decoding the boot-block layout.
 * The 4352-byte window is an investigation bound, not detected page geometry. */
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
struct ln_n58_storage_time ln_n58_raw_read_time;
static uint32_t raw_window(unsigned bank,unsigned page,uint8_t *out){
#else
uint32_t ln_n58_nand_raw_window(unsigned bank,unsigned page,uint8_t *out){
#endif
#ifdef LINNET_N58_NATIVE_MMU
    if(!dma_range(out,4352)||!dma_range(raw_tail,512))return 6;
#endif
    uintptr_t target=(uintptr_t)out,tail=(uintptr_t)raw_tail;
    if(!target||(target&31u)||target>UINTPTR_MAX-4352u||
       !(target+4352u<=tail||tail+sizeof(raw_tail)<=target)||
       dma_unfinished||bank>=4||page>=0x100000u)return 6;
#ifdef LINNET_N58_RAW_READ_PROBE
    uint32_t first_transfer=dma_completed;raw_transfers=0;raw_result=0;
#endif
    uint32_t clocks=REG(0x3c500048u),pins6=REG(0x3cf000c0u),
        pins7=REG(0x3cf000e0u),pins8=REG(0x3cf00100u),result=5;
    REG(0x3c500048u)=clocks&~((1u<<5)|(1u<<9));
    if(inherited_dma()){REG(0x3c500048u)=clocks;return 6;}
    REG(0x3cf000c0u)=(pins6&15u)|0x22222220u;
    REG(0x3cf000e0u)=0x22222222u;
    REG(0x3cf00100u)=(pins8&0xff0000f0u)|0x00333302u;
    FMI(4)=0x1f0e0;
#ifdef LINNET_N58_RAW_READ_PROBE
    FMI(0)=(0x43801u&~0xff000u)|raw_timing|0x800u|(1u<<(bank+1));raw_ctrl_start=FMI(0);
#else
    FMI(0)=0x43801u|0x800u|(1u<<(bank+1));
#endif
    FMI(0x48)=UINT32_MAX;
    if(!command(bank,0))goto done;
    FMI(0x2c)=4;FMI(0xc)=page<<16;FMI(0x10)=page>>16;FMI(4)=0xe1;
    if(!wait(4)||!command(bank,0x30))goto done;
    FMI(4)=0x1000e0;if(!command(bank,0x70))goto done;
    FMI(4)=0x2a;if(!wait(0x800000))goto done;
    FMI(0x14)=0;FMI(4)=0xe0;if(!command(bank,0))goto done;
    for(unsigned offset=0;offset<4352;offset+=512){
        FMI(0x30)=offset==4096?255:511;FMI(0x14)=1;FMI(0x24)=0;FMI(4)=0x22;
        if(!wait(8))goto done;
        uint8_t *receive=offset==4096u?raw_tail:out+offset;
        FMI(0x34)=(uint32_t)(uintptr_t)receive;FMI(0x38)=7;
        dma_barrier();
        FMI(0)=(FMI(0)&~1024u)|(1u<<24)|1;FMI(0x14)=256;
#ifdef LINNET_N58_RAW_READ_PROBE
        raw_ctrl_dma=FMI(0);
#endif
        if(!dma_transfer(0x1a0,512))goto done;
        if(offset==4096u){
            dma_barrier();
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
            /* The completed 512-byte DMA remains in raw_tail. Copy only its
             * valid 256-byte CPU span; retain both surrounding DMA barriers. */
            ln_memory_copy(out+offset,raw_tail,256u);
#else
            for(unsigned n=0;n<256u;n++)out[offset+n]=raw_tail[n];
#endif
        }
    }
    dma_barrier();result=1;
done:
#ifdef LINNET_N58_RAW_READ_PROBE
    raw_transfers=dma_completed-first_transfer;raw_result=result;
#endif
    /* An incomplete DMA retains its buffers, GPIO and controller ownership. */
    if(dma_unfinished)return 6;
    FMI(0)=0x43800;FMI(0x48)=UINT32_MAX;FMI(0x810)=0x7f;
    REG(0x3cf000c0u)=pins6;REG(0x3cf000e0u)=pins7;REG(0x3cf00100u)=pins8;
    REG(0x3c500048u)=clocks;
    return result;
}

#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
uint32_t ln_n58_nand_raw_window(unsigned bank,unsigned page,uint8_t *out){
    uint32_t begin=ln_time_us();
    uint32_t result=raw_window(bank,page,out);
    uint32_t elapsed=ln_time_us()-begin;
    ln_n58_raw_read_time.calls++;ln_n58_raw_read_time.total_us+=elapsed;
    struct ln_n58_storage_time *role=&ln_n58_read_by_role[ln_n58_current_read_role];
    role->calls++;role->total_us+=elapsed;
    return result;
}
#endif

#ifdef LINNET_N58_RAW_READ_PROBE
void ln_n58_raw_read_probe_status(uint32_t out[8]){
    const uint32_t values[]={raw_ctrl_start,raw_ctrl_dma,dma_address,dma_bytes,dma_status,
        raw_transfers,raw_result,(uint32_t)(uintptr_t)raw_tail};
    for(unsigned n=0;n<8u;n++)out[n]=values[n];
}
#endif
