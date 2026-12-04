/* Original SRAM-side S5L8720 memory bring-up. Controller register facts are
 * described in the target README; this is not the Classic MIU driver.
 * Establish the Nano operating clock with the existing PMU rails. No NAND
 * commands or PMU voltage-setting commands occur here. */
#include <stdint.h>
#include <stdbool.h>
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define MIU(o) REG(0x3d700000u+(o))
#define MIU_CLOCK_MASK (1u<<12)
#define MIU_RETENTION_CLOCK_MASK (1u<<17)
static bool initialized;
static uint32_t phase;
bool ln_n58_memory_available(void);
static void put32(uint8_t *out,uint32_t value){for(unsigned n=0;n<4;n++)out[n]=(uint8_t)(value>>(n*8));}
static void drain(void){uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");}
static bool operating_clock(void){
    uint32_t chip=REG(0x3d100008u);bool epoch=(chip&1u)!=0;
    return (chip&0xffff0000u)==0x87200000u&&REG(0x3c50003cu)==0&&
           (REG(0x3c500000u)&0xc000ffffu)==(epoch?0x40001000u:0xc0001000u)&&
           REG(0x3c500044u)==0x10001u&&
           REG(0x3c500020u)==(epoch?0x06008501u:0x03008501u)&&
           (REG(0x3c500004u)&0x7f7f7f7fu)==0x00404040u&&
           (REG(0x3c500040u)&0x11u)==0x11u;
}
#ifndef LINNET_N58_SDRAM_RUNTIME
static bool known_clocks(void){
    if(operating_clock())return true;
    if((REG(0x3c500000u)&0xc000ffffu)!=0x40001000u||
       (REG(0x3c500040u)&0x11u)!=0x11u)return false;
    uint32_t pll=REG(0x3c500020u),div=REG(0x3c500004u)&0x7f7f7f7fu;
    return pll==0x06006c01u&&div==0x00404240u;
}
extern void ln_n58_i2c_probe(unsigned,unsigned,unsigned,uint8_t out[64]);
static bool clock_wait(uint32_t address,uint32_t mask,uint32_t expected){
    for(unsigned n=0;n<2000000;n++)if((REG(address)&mask)==expected)return true;
    return false;
}
static bool prepare_clock(void){
    if(operating_clock())return true;
    if(!known_clocks()||REG(0x3c500044u)!=0x10001u)return false;
    uint8_t power[64];ln_n58_i2c_probe(0x73,0x14,1,power);
    if(power[8]!=1||power[16]!=0x13||power[52]!=31)return false;
    uint32_t control=REG(0x3c50003cu);
    if(control!=0&&control!=0x2200u)return false;
    bool epoch=(REG(0x3d100008u)&1u)!=0;
    /* Register facts from Apple Nano 1.0.4 body 0xe6ec. Execute only from
     * SRAM with SDRAM stopped, using the existing core rail setting. */
    REG(0x3c500000u)=epoch?0:0x80000000u;
    if(!clock_wait(0x3c500000u,15,0))return false;
    REG(0x3c500004u)=0;
    if(!clock_wait(0x3c500004u,0x003e3e00u,0))return false;
    REG(0x3c500044u)=0;REG(0x3c50003cu)=0;
    REG(0x3c500020u)=epoch?0x06008501u:0x03008501u;
    REG(0x3c500030u)=39900;
    REG(0x3c500044u)=1;REG(0x3c500044u)=0x10001;
    if(!clock_wait(0x3c500040u,0x11,0x11))return false;
    REG(0x3c500004u)=0x00404040u;
    if(!clock_wait(0x3c500004u,0x003e3e3eu,0))return false;
    REG(0x3c500000u)=epoch?0x40001000u:0xc0001000u;
    return clock_wait(0x3c500000u,15,0)&&operating_clock();
}
static bool wait_bits(unsigned offset,uint32_t mask,uint32_t expected){
    for(unsigned n=0;n<2000000;n++)if((MIU(offset)&mask)==expected)return true;
    return false;
}
static bool command(unsigned opcode){
    MIU(0x104)=0x33u|(opcode<<8);
    if(!wait_bits(0x104,0x110000u,0))return false;
    for(unsigned n=0;n<3;n++)MIU(0x104)=0x33;
    return true;
}
static unsigned address(unsigned n){return !n?0:n==24?0x1fffffcu:1u<<(n+1);}
static bool geometry_sane(void){
    /* Actual boot admission: reject aliasing within the model's documented
     * 32 MiB window before loading code or allocating a framebuffer there.
     * Restore all sampled words; no manufacturer/size inference from USB. */
    uint32_t before[25];bool ok=true;
    for(unsigned n=0;n<25;n++)before[n]=REG(0x08000000u+address(n));
    for(unsigned n=0;n<25;n++)REG(0x08000000u+address(n))=0x4c4e4e34u^(address(n)*0x9e3779b9u);
    drain();
    for(unsigned n=0;n<25;n++)if(REG(0x08000000u+address(n))!=(0x4c4e4e34u^(address(n)*0x9e3779b9u)))ok=false;
    for(unsigned n=25;n;n--)REG(0x08000000u+address(n-1))=before[n-1];
    drain();
    for(unsigned n=0;n<25;n++)if(REG(0x08000000u+address(n))!=before[n])ok=false;
    return ok;
}
#endif
void ln_n58_memory_prepare(uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','M','E','M','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    uint32_t status=64;
    uint32_t gate3=REG(0x3c500068u),gate4=REG(0x3c50006cu);
    bool opened=false,started=false,had_active=false;
    put32(out+16,REG(0x3c500000u));put32(out+20,REG(0x3c500004u));
    put32(out+24,REG(0x3c500020u));put32(out+28,REG(0x3c500040u));
    put32(out+60,REG(0x3cf00384u));
    if(initialized){status=ln_n58_memory_available()?1:64;goto done;}
#ifdef LINNET_N58_SDRAM_RUNTIME
    /* Training and alias probes must never overwrite executing SDRAM code.
     * This runtime only observes the controller admitted by its SRAM loader. */
    phase=11;status=ln_n58_memory_available()?1:64;initialized=status==1;
#else
    /* Admit documented DFU/Apple clock states before preparing the complete
     * operating clock. Never derive clock settings from a retail identity. */
    if(!known_clocks())goto done;
    /* Apple Nano 1.0.4 bootloader body 0xe9fc explicitly clears GPIO+0x384
     * and selects mode 1 / 32 MiB geometry. The retained pad register is not
     * a hardware-variant identity. Mode 1 geometry requires its own timings
     * to retain SDRAM contents. */
    uint32_t pads=REG(0x3cf00384u);
    status=65;if(pads!=0&&pads!=0x155)goto done;
    /* Bank 3 bit 12 enables access to the MIU registers. */
    REG(0x3c500068u)=gate3&~MIU_CLOCK_MASK;opened=true;
    had_active=MIU(0)||MIU(8);
    /* PWR4 bit 17 is required for untouched SDRAM retention. Its precise
     * hardware function is unconfirmed. Keep it enabled while MIU is active,
     * preserving all other gates; the SDRAM observer never changes it. */
    REG(0x3c50006cu)=REG(0x3c50006cu)&~MIU_RETENTION_CLOCK_MASK;
    status=70;if(REG(0x3c50006cu)&MIU_RETENTION_CLOCK_MASK)goto done;
    if(had_active){
        if(!pads&&(REG(0x3cf00388u)&3u)==1&&MIU(0)==1&&MIU(8)==1&&
           MIU(0x100)==0x09101030u){
            if(operating_clock())goto qualify;
            /* Discard the exact earlier SRAM-owned research configuration
             * before clock changes; no executing SDRAM code uses this path. */
            MIU(8)=0;drain();MIU(0)=0;had_active=false;
        }else goto done;
        /* Cold initialization must start from a stopped controller; do not
         * carry state forward from a different active memory profile. */
    }
    phase=12;status=68;if(!prepare_clock())goto done;
    /* Nano board prerequisite in Apple 1.0.4 body 0xe8dc and the pinned
     * GPIO hardware reference. Preserve the unrelated upper pad controls. */
    REG(0x3cf00388u)=(REG(0x3cf00388u)&~3u)|1u;
    status=66;if((REG(0x3cf00388u)&3u)!=1)goto done;
    REG(0x3cf00384u)=0;
    status=65;if(REG(0x3cf00384u))goto done;
    phase=1;started=true;MIU(0)=1;
    status=6;if(MIU(0)!=1)goto done;
    static const struct {uint16_t offset;uint32_t value;} setup[]={
        {0x100,0x1030},{0x11c,0xff},{0x120,0xff},
        {0x114,0x8aac25},{0x124,0x50d67e5},{0x118,8},
        {0x108,0x2000b},{0x148,4},{0x14c,0}
    };
    for(unsigned n=0;n<sizeof(setup)/sizeof(setup[0]);n++)MIU(setup[n].offset)=setup[n].value;
    phase=2;status=2;MIU(0x140)=0x3b3b2;
    if(!wait_bits(0x140,2,2))goto done;
    phase=3;status=3;MIU(0x140)=0x3b3b3;
    if(!wait_bits(0x144,3,3))goto done;
    uint32_t training=MIU(0x144);
    MIU(0x140)=0xff53b3b0u+((training<<2)&0x0ff00000u);
    MIU(0x150)=0x10;
    phase=4;status=4;
    MIU(0x104)=0x33;
    if(!command(2))goto done; /* all-bank precharge */
    phase=5;if(!command(3)||!command(3))goto done;
    phase=6;MIU(0x110)=0x33; /* burst length 8, CAS latency 3 */
    if(!command(1))goto done;
    phase=7;MIU(0x110)=0x8040; /* full refresh, Nano profile drive */
    if(!command(1))goto done;
    phase=8;MIU(0x10c)=0x40;MIU(0x100)|=0x09100000;
    MIU(0x11c)=0x19;MIU(0x120)=1;MIU(0x108)=0x2100b;MIU(8)=1;
    REG(0x3e000008u)=0x1f;
qualify:
    phase=9;status=7;if(!geometry_sane())goto done;
    initialized=true;phase=10;status=1;
#endif
done:
    put32(out+16,REG(0x3c500000u));put32(out+20,REG(0x3c500004u));
    put32(out+24,REG(0x3c500020u));put32(out+28,REG(0x3c500040u));
    put32(out+8,status);put32(out+12,phase);
    /* A refused clock envelope can leave MIU gated. Do not touch its
     * registers on that path just to construct the failure response. */
    if(!(REG(0x3c500068u)&MIU_CLOCK_MASK)&&(opened||initialized||operating_clock())){
        put32(out+32,MIU(0));put32(out+36,MIU(8));put32(out+40,MIU(0x100));
        put32(out+44,MIU(0x104));put32(out+48,MIU(0x140));put32(out+52,MIU(0x144));
    }
    put32(out+56,initialized?1:0);
    put32(out+60,REG(0x3cf00384u));
    if(opened&&!initialized){
        if(started){MIU(8)=0;drain();MIU(0)=0;}
        if(!had_active){
            REG(0x3c50006cu)=(REG(0x3c50006cu)&~MIU_RETENTION_CLOCK_MASK)|
                             (gate4&MIU_RETENTION_CLOCK_MASK);
            REG(0x3c500068u)=(REG(0x3c500068u)&~MIU_CLOCK_MASK)|(gate3&MIU_CLOCK_MASK);
        }
    }
}
static bool accessible(uint32_t offset,unsigned bytes,bool writing){
    (void)writing;
    if((offset&3u)||(bytes&3u)||!bytes||offset>0x02000000u||bytes>0x02000000u-offset)return false;
#ifdef LINNET_N58_SDRAM_RUNTIME
#ifdef LINNET_N58_NATIVE_DISPLAY
    if(writing&&offset<0x00650000u&&offset+bytes>0x00600000u)return false;
#endif
#ifdef LINNET_N58_NATIVE_IMAGE_READER
    /* The filesystem image reader owns the entire executable-image staging
     * reservation, even between reads and validation. Host fills/copies cannot
     * race a candidate or change a previously reported validated image. */
    if(writing&&offset<0x00c00000u&&offset+bytes>0x00800000u)return false;
#endif
#ifdef LINNET_N58_FILESYSTEM_AUTOBOOT
    if(writing&&offset<327680)return false;
#else
    if(writing&&offset<262144)return false;
#endif
#endif
    if(REG(0x3c500068u)&MIU_CLOCK_MASK)return false;
    if(REG(0x3c50006cu)&MIU_RETENTION_CLOCK_MASK)return false;
    if(REG(0x3c50003cu))return false;
    if(!operating_clock())return false;
    if(MIU(8)!=1)return false;
    return REG(0x3cf00384u)==0&&(REG(0x3cf00388u)&3u)==1&&
           MIU(0)==1&&MIU(0x100)==0x09101030u&&
           MIU(0x108)==0x2100bu;
}
bool ln_n58_memory_available(void){return accessible(65536,4,false);}
#ifdef LINNET_N58_COMPRESSED_RUNTIME
#include "packed_runtime.h"
uint32_t ln_n58_memory_unpack(const uint8_t *source,unsigned stored,unsigned bytes){
    if(bytes>0xffb0u||!accessible(0,bytes,true))return 64;
    if(!ln_n58_runtime_unpack(source,stored,(uint8_t *)(uintptr_t)0x08000000u,bytes))return 2;
    drain();return 1; /* The first stage verifies every expanded byte by CRC. */
}
#endif
bool ln_n58_memory_read(uint32_t offset,uint8_t *out,unsigned bytes){
    if(bytes>64||!accessible(offset,bytes,false))return false;
    volatile const uint32_t *ram=(volatile const uint32_t *)(uintptr_t)(0x08000000u+offset);
    drain();for(unsigned n=0;n<bytes;n+=4)put32(out+n,*ram++);
    return true;
}
uint32_t ln_n58_memory_copy(uint32_t offset,const uint8_t *source,unsigned bytes){
    if(bytes>0xffb0u||!accessible(offset,bytes,true))return 64;
    volatile uint32_t *ram=(volatile uint32_t *)(uintptr_t)(0x08000000u+offset);
    const uint32_t *words=(const uint32_t *)(const void *)source;
    for(unsigned n=0;n<bytes/4;n++)ram[n]=words[n];
    drain();for(unsigned n=0;n<bytes/4;n++)if(ram[n]!=words[n])return 2;
    return 1;
}
uint32_t ln_n58_memory_fill(unsigned block,unsigned halfword){
    if(block>=512||halfword>65535||!accessible(block*65536u,65536,true))return 64;
    volatile uint32_t *ram=(volatile uint32_t *)(uintptr_t)(0x08000000u+block*65536u);
    uint32_t word=halfword|(halfword<<16);
    for(unsigned n=0;n<16384;n++)ram[n]=word;
    drain();for(unsigned n=0;n<16384;n++)if(ram[n]!=word)return 2;
    return 1;
}
