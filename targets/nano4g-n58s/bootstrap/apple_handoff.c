/* Linnet-owned read-only return to Apple's verified 1.0.4 bootloader.
 * The public firmware hashes are model-wide, not connected-unit identities.
 * No BootROM callbacks, key extraction, NAND program or erase is used. */
#include <stdint.h>
#include <stdbool.h>
#include "sha256.h"
#include "apple_image.h"
#include "boot_trace.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define AES(o) REG(0x38c00000u+(o))
extern uint32_t ln_n58_nand_boot_read(unsigned,unsigned,uint8_t *);
uint32_t ln_n58_apple_handoff_status;
uint32_t ln_n58_apple_handoff_bank;
static uint8_t first_page[1536] __attribute__((aligned(32)));
static const uint8_t encrypted_hash[32]=LINNET_APPLE_IMAGE_HASH;
static const uint8_t plaintext_hash[32]=LINNET_APPLE_BODY_HASH;
static uint32_t prepared_bytes,prepared_entry;
static uint32_t get32(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static bool hash_matches(const uint8_t *data,uint32_t bytes,const uint8_t expected[32]){
    struct ln_sha256 state;uint8_t result[32];
    ln_sha256_init(&state);ln_sha256_update(&state,data,bytes);ln_sha256_finish(&state,result);
    uint32_t different=0;for(unsigned n=0;n<32;n++)different|=result[n]^expected[n];
    return different==0;
}
static bool decrypt(uint8_t *body,uint32_t bytes){
    uint32_t clocks=REG(0x3c500048u);
    REG(0x3c500048u)=clocks&~(1u<<7);
    AES(8)=1;AES(8)=0;AES(0)=1;AES(0x10)=0;AES(0x8c)=0;
    for(unsigned n=0;n<4;n++)AES(0x74+4*n)=0;
    AES(0x6c)=1;AES(0x88)=~1u;AES(0x14)=0x0e;
    AES(0x18)=bytes;AES(0x24)=bytes;AES(0x2c)=bytes;AES(0x34)=bytes;
    AES(0x20)=(uint32_t)(uintptr_t)body;
    AES(0x28)=(uint32_t)(uintptr_t)body;
    AES(0x30)=(uint32_t)(uintptr_t)body;
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");
    AES(4)=1;bool complete=false;
    for(unsigned n=0;n<8000000u;n++)if(AES(12)&15u){complete=true;break;}
    if(!complete){AES(8)=1;AES(8)=0;}
    REG(0x3c500048u)=clocks;
    return complete;
}
void ln_n58_apple_handoff(void){
    uint8_t *const image=(uint8_t *)(uintptr_t)0x22000000u;
    uint32_t body_bytes=0,entry=0;
    bool found=false;
    ln_n58_apple_handoff_status=1;
    ln_n58_apple_handoff_bank=UINT32_MAX;
    for(unsigned slot=0;slot<4;slot++){
        unsigned bank=(slot+1u)&3u;
        if(ln_n58_nand_boot_read(bank,0,first_page)!=1)continue;
        static const uint8_t magic[]={'8','7','2','0','2','.','0',3};
        unsigned match=0;for(unsigned n=0;n<8;n++)match|=first_page[n]^magic[n];
        if(match)continue;
        uint32_t data_bytes=get32(first_page+16),body=get32(first_page+12),jump=get32(first_page+8);
        if(!body||(body&31u)||body>data_bytes||data_bytes>0x24c00||
           jump>=body||(jump&3u))continue;
        uint32_t image_bytes=0x600+data_bytes;
        bool read=true;
        for(unsigned page=0,offset=0;offset<image_bytes;page++,offset+=1536)
            if(ln_n58_nand_boot_read(bank,page,image+offset)!=1){read=false;break;}
        if(!read||!hash_matches(image,image_bytes,encrypted_hash))continue;
        body_bytes=body;entry=jump;found=true;ln_n58_apple_handoff_bank=bank;break;
    }
    if(!found){ln_n58_apple_handoff_status=2;return;}
    ln_n58_apple_handoff_status=3;
    if(!decrypt(image+0x600,body_bytes)){ln_n58_apple_handoff_status=4;return;}
    if(!hash_matches(image+0x600,body_bytes,plaintext_hash)){
        ln_n58_apple_handoff_status=5;return;
    }
    prepared_bytes=body_bytes;prepared_entry=entry;ln_n58_apple_handoff_status=6;
}
bool ln_n58_apple_handoff_ready(void){
    return ln_n58_apple_handoff_status==6&&prepared_bytes&&
        hash_matches((const uint8_t *)(uintptr_t)0x22000600u,prepared_bytes,plaintext_hash);
}
void ln_n58_apple_handoff_jump(void){
    if(!ln_n58_apple_handoff_ready()){ln_n58_apple_handoff_status=8;return;}
    REG(0x38400804u)|=2u;REG(0x38400018u)=0;ln_n58_trace_usb(60,0);
    bool idle=false;
    for(unsigned n=0;n<2000000;n++)if(REG(0x38400010u)&(1u<<31)){idle=true;break;}
    if(!idle){ln_n58_apple_handoff_status=9;ln_n58_trace_usb(61,1);return;}
    REG(0x38400010u)=1;
    bool stopped=false;
    for(unsigned n=0;n<2000000;n++)if(!(REG(0x38400010u)&1u)){stopped=true;break;}
    if(!stopped){ln_n58_apple_handoff_status=9;ln_n58_trace_usb(61,2);return;}
    idle=false;
    for(unsigned n=0;n<2000000;n++)if(REG(0x38400010u)&(1u<<31)){idle=true;break;}
    if(!idle){ln_n58_apple_handoff_status=9;ln_n58_trace_usb(61,3);return;}
    ln_n58_trace_usb(62,0);
    uint8_t *const image=(uint8_t *)(uintptr_t)0x22000000u;
    for(uint32_t n=0;n<prepared_bytes;n++)image[n]=image[0x600+n];
    uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c10,4\n"
                     "mcr p15,0,%0,c7,c5,0\n"
                     "mcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
    ((void (*)(void))(uintptr_t)(0x22000000u+prepared_entry))();
    ln_n58_apple_handoff_status=7;
}
