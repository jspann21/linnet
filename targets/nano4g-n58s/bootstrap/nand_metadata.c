/* Original read-only filesystem metadata admission. Only metadata and a
 * complete raw-window CRC leave this function; the scratch page is cleared.
 * Unknown geometry/parity and any BCH mismatch remain explicit failures. */
#include <stdint.h>
#include <stdbool.h>
#include "bch.h"
extern uint32_t ln_n58_nand_raw_window(unsigned,unsigned,uint8_t *);
static uint8_t page[4352] __attribute__((aligned(32)));
static void put32(uint8_t *out,uint32_t value){for(unsigned n=0;n<4;n++)out[n]=(uint8_t)(value>>(8*n));}
static bool erased(unsigned bytes){
    for(unsigned n=0;n<bytes;n++)if(page[n]!=255)return false;
    return true;
}
static bool exact(unsigned parity){
    unsigned offset=10;
    for(unsigned sector=0;sector<8;sector++){
        const uint8_t *code=page+offset,*data=code+parity;
        if(!ln_n58_bch_exact(data,page,sector?0:10,code,parity))return false;
        offset+=parity+512;
    }
    return true;
}
static uint32_t checksum(unsigned bytes){
    uint32_t crc=~0u;
    for(unsigned n=0;n<bytes;n++){
        crc^=page[n];
        for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^(0xedb88320u&-(crc&1u));
    }
    return ~crc;
}
static void metadata(unsigned bank,unsigned row,unsigned spare,unsigned correction_parity,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','N','M','D','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    if(correction_parity)out[6]='C';
    unsigned status=64,parity=0,corrected=0;uint32_t hardware=6,crc=0,fixed_crc=0;
    if(bank>=4||row>=0x100000u||(spare!=128&&spare!=218))goto done;
    if(correction_parity&&((correction_parity!=13&&correction_parity!=26)||
       10+8*(512+correction_parity)>4096+spare))goto done;
    hardware=ln_n58_nand_raw_window(bank,row,page);status=5;
    if(hardware!=1)goto done;
    crc=fixed_crc=checksum(4096+spare);
    if(erased(4096+spare)){status=2;goto done;}
    status=3;
    if(correction_parity){
        unsigned offset=10;
        for(unsigned sector=0;sector<8;sector++){
            uint8_t *code=page+offset,*data=code+correction_parity;
            int bits=ln_n58_bch_correct(data,page,sector?0:10,code,correction_parity);
            if(bits<0)goto done;
            out[56+sector]=(uint8_t)bits;corrected+=(unsigned)bits;
            offset+=512+correction_parity;
        }
        parity=correction_parity;
    }else{
        bool bch8=exact(13),bch16=spare>=218&&exact(26);
        if(bch8==bch16)goto done;
        parity=bch8?13:26;
    }
    status=1;
    fixed_crc=checksum(10+8*(512+parity));
    for(unsigned n=0;n<10;n++)out[24+n]=page[n];
done:
    put32(out+8,status);put32(out+12,hardware);put32(out+16,parity);put32(out+20,spare);
    put32(out+36,crc);put32(out+40,bank);put32(out+44,row);
    put32(out+48,corrected);put32(out+52,fixed_crc);
    for(unsigned n=0;n<sizeof(page);n++)page[n]=0;
}
void ln_n58_nand_metadata(unsigned bank,unsigned row,unsigned spare,uint8_t out[64]){
    metadata(bank,row,spare,0,out);
}
void ln_n58_nand_metadata_corrected(unsigned bank,unsigned row,unsigned spare,unsigned parity,uint8_t out[64]){
    metadata(bank,row,spare,parity,out);
}
