/* Bounded SRAM startup evidence, independent of SDRAM/USB initialization.
 * The 256-byte slot is above the SRAM stack and below the handoff trampoline.
 * BootROM preservation across reset is unqualified: absent/damaged records
 * are reported as absent. These records contain build/stage/register state,
 * never a unit identifier. No NAND operation exists here. */
#include <stdint.h>
#include <stdbool.h>
#include "monitor_build.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
static volatile uint8_t *const record=(volatile uint8_t *)(uintptr_t)0x2202d000u;
static uint8_t previous[256];
static const uint8_t magic[]={'L','N','N','4','B','T','R','1'};
static const uint8_t build[32]=LINNET_N58_MONITOR_BUILD;
static uint32_t checksum(const volatile uint8_t *p){
    uint32_t crc=~0u;
    for(unsigned n=0;n<252;n++){crc^=p[n];for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^(0xedb88320u&-(crc&1u));}
    return ~crc;
}
static uint32_t get32(const volatile uint8_t *p){return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void put32(unsigned offset,uint32_t value){for(unsigned n=0;n<4;n++)record[offset+n]=(uint8_t)(value>>(8*n));}
void ln_n58_trace(unsigned stage,uint32_t detail){
    put32(8,stage);put32(12,detail);
    bool failure=stage==14||stage==27||stage==28||stage==29||stage==44||stage==45||
                 stage==51||stage==61||stage==71||((stage==21||stage==23)&&detail!=1);
    if(failure&&!get32(record+72)){
        put32(72,stage);put32(76,detail);put32(80,get32(record+68));
        for(unsigned n=0;n<5;n++)put32(84+4*n,get32(record+48+4*n));
    }
    put32(252,checksum(record));
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
}
/* Only call after the caller has admitted/accessed the USB register block.
 * Entry, PMU and MIU markers must never touch a possibly gated peripheral. */
void ln_n58_trace_usb(unsigned stage,uint32_t detail){
    put32(48,REG(0x38400010u));put32(52,REG(0x38400008u));put32(56,REG(0x38400804u));
    put32(60,REG(0x38400914u));put32(64,REG(0x38400b14u));
    put32(68,stage);ln_n58_trace(stage,detail);
}
void ln_n58_trace_start(void){
    bool valid=true;for(unsigned n=0;n<8;n++)if(record[n]!=magic[n])valid=false;
    if(valid&&get32(record+252)==checksum(record))
        for(unsigned n=0;n<256;n++)previous[n]=record[n];
    for(unsigned n=0;n<256;n++)record[n]=0;
    for(unsigned n=0;n<8;n++)record[n]=magic[n];
    for(unsigned n=0;n<32;n++)record[16+n]=build[n];
    ln_n58_trace(1,0);
}
void ln_n58_trace_pmu(unsigned slot,const uint8_t out[64]){
    if(slot<2)for(unsigned n=0;n<64;n++)record[124+64*slot+n]=out[n];
}
void ln_n58_trace_read(unsigned chunk,uint8_t out[64]){
    const volatile uint8_t *p=chunk<4?record:previous;
    unsigned offset=(chunk%4)*64;
    for(unsigned n=0;n<64;n++)out[n]=p[offset+n];
}
