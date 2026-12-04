/* BCH verification and bounded SDRAM-only algebraic error correction.
 * Generators are derived over GF(2^13), primitive polynomial 0x201b.
 * These are format constants, independent of a particular NAND population. */
#include "bch.h"
static const uint8_t polynomial8[]={
    0x15,0xf9,0x14,0xe0,0x7b,0x0c,0x13,0x87,0x41,0xc5,0xc4,0xfb,0x23};
static const uint8_t polynomial16[]={
    0xcb,0xbe,0x3f,0x0d,0xbe,0xc5,0x63,0xb5,0xfb,0x20,0xff,0x07,0xf7,
    0xaa,0x45,0xff,0x02,0x6f,0xb3,0x78,0xa6,0x01,0xcd,0xd0,0xfd,0xd1};
#if defined(LINNET_N58_BCH_FAST) && !defined(LINNET_N58_COMPACT_BCH_TABLES) && \
    (defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) || \
     (defined(LINNET_IMAGE_BOOT) && defined(LINNET_N58_STANDALONE_CANDIDATE) && \
      defined(LINNET_N58_RECOVERY_LINK_CANDIDATE) && defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE)))
#define LINNET_N58_BCH_WORDS
/* Full Recovery shares the OS's cached CPU tables. Compact maintenance images
 * keep their existing byte tables and workspace budget. */
/* Each row stores the original remainder in big-endian numeric words. The last
 * word has zero low padding (three bytes for t=8, two bytes for t=16). */
static uint32_t words8[4u*256u*4u],words16[4u*256u*7u];
static bool words8_ready,words16_ready;
static uint32_t *word_table(unsigned bytes,unsigned words){
    uint32_t *table=bytes==13u?words8:words16;
    bool *ready=bytes==13u?&words8_ready:&words16_ready;
    if(*ready)return table;
    const uint8_t *polynomial=bytes==13u?polynomial8:polynomial16;
    uint32_t generator[7]={0};
    for(unsigned j=0;j<bytes;j++)
        generator[j/4u]|=(uint32_t)polynomial[j]<<(24u-8u*(j%4u));
    for(unsigned value=0;value<256u;value++){
        uint32_t *row=table+value*words;
        row[0]=(uint32_t)value<<24;
        for(unsigned j=1;j<words;j++)row[j]=0;
        for(unsigned bit=0;bit<8u;bit++){
            uint32_t mask=0u-(row[0]>>31);
            for(unsigned j=0;j+1u<words;j++)
                row[j]=((row[j]<<1)|(row[j+1u]>>31))^(generator[j]&mask);
            row[words-1u]=(row[words-1u]<<1)^(generator[words-1u]&mask);
        }
    }
    for(unsigned slice=1;slice<4;slice++){
        const uint32_t *prior=table+(slice-1u)*256u*words;
        uint32_t *next=table+slice*256u*words;
        for(unsigned value=0;value<256u;value++){
            const uint32_t *r=prior+value*words,*feedback=table+(r[0]>>24)*words;
            for(unsigned j=0;j<words;j++)
                next[value*words+j]=((r[j]<<8)|(j+1u<words?r[j+1u]>>24:0u))^feedback[j];
        }
    }
    *ready=true;return table;
}
static bool word_output_overlaps(const uint8_t *out,unsigned length,const uint8_t *in,unsigned bytes){
    uintptr_t a=(uintptr_t)out,b=(uintptr_t)in;
    return bytes&&(a<=b?b-a<length:a-b<bytes);
}
static inline __attribute__((always_inline)) void calculate_words(const uint8_t *data,const uint8_t *metadata,
    unsigned metadata_bytes,uint8_t *out,unsigned parity_bytes,unsigned words){
    uint32_t remainder[7]={0};
    const uint32_t *table=word_table(parity_bytes,words);
    for(unsigned byte=0;byte<512u;byte+=4u){
        uint32_t value=remainder[0]^((uint32_t)data[byte]<<24)^((uint32_t)data[byte+1u]<<16)^
            ((uint32_t)data[byte+2u]<<8)^data[byte+3u];
        const uint32_t *a=table+(768u+(value>>24))*words,*b=table+(512u+((value>>16)&255u))*words;
        const uint32_t *c=table+(256u+((value>>8)&255u))*words,*d=table+(value&255u)*words;
#pragma clang loop unroll(full)
        for(unsigned j=0;j<words;j++)
            remainder[j]=(j+1u<words?remainder[j+1u]:0u)^a[j]^b[j]^c[j]^d[j];
    }
    for(unsigned byte=0;byte<metadata_bytes;byte++){
        uint8_t input=metadata[byte];
        const uint32_t *row=table+((remainder[0]>>24)^input)*words;
#pragma clang loop unroll(full)
        for(unsigned j=0;j+1u<words;j++)
            remainder[j]=((remainder[j]<<8)|(remainder[j+1u]>>24))^row[j];
        remainder[words-1u]=(remainder[words-1u]<<8)^row[words-1u];
    }
    for(unsigned j=0;j<parity_bytes;j++)
        out[j]=(uint8_t)(remainder[j/4u]>>(24u-8u*(j%4u)));
}
#elif defined(LINNET_N58_BCH_FAST)
/* SDRAM-only byte remainders. Maintenance payloads retain their qualified
 * bitwise path and SRAM budget. Both tables are derived from the same format
 * polynomials, with no NAND contents or unit data in the lookup tables. */
#ifdef LINNET_N58_COMPACT_BCH_TABLES
/* Boot-only compact profile: the existing64KiB ECC reservation has room for
 * these derived tables AND both field arrays. Ready flags remain ordinary BSS
 * and are reset before NOLOAD workspace is reused. Native OS keeps its existing
 * resident/cached byte tables unless separately qualified. */
#define BYTE_TABLE __attribute__((section(".dram.ecc"),aligned(32)))
#else
#define BYTE_TABLE
#endif
static uint8_t table8[256][13] BYTE_TABLE;
static uint8_t table16[256][26] BYTE_TABLE;
#undef BYTE_TABLE
static bool table8_ready,table16_ready;
static uint8_t *byte_table(unsigned parity_bytes){
    uint8_t *table=parity_bytes==13?&table8[0][0]:&table16[0][0];
    bool *ready=parity_bytes==13?&table8_ready:&table16_ready;
    if(*ready)return table;
    const uint8_t *polynomial=parity_bytes==13?polynomial8:polynomial16;
    for(unsigned value=0;value<256;value++){
        uint8_t *row=table+value*parity_bytes;
        row[0]=(uint8_t)value;
        for(unsigned n=1;n<parity_bytes;n++)row[n]=0;
        for(unsigned bit=0;bit<8;bit++){
            unsigned carry=row[0]>>7;
            for(unsigned n=0;n<parity_bytes;n++)
                row[n]=(uint8_t)((row[n]<<1)|(n+1<parity_bytes?row[n+1]>>7:0));
            if(carry)for(unsigned n=0;n<parity_bytes;n++)row[n]^=polynomial[n];
        }
    }
    *ready=true;return table;
}
#endif
static void calculate(const uint8_t *data,const uint8_t *metadata,unsigned metadata_bytes,
                       uint8_t *remainder,unsigned parity_bytes){
#ifdef LINNET_N58_BCH_WORDS
    /* The byte implementation exposes output updates to overlapping inputs.
     * Use the same in-place bit recurrence for that uncommon public API case. */
    if(!word_output_overlaps(remainder,parity_bytes,data,512u)&&
       !word_output_overlaps(remainder,parity_bytes,metadata,metadata_bytes)){
        if(parity_bytes==13u)calculate_words(data,metadata,metadata_bytes,remainder,13u,4u);
        else calculate_words(data,metadata,metadata_bytes,remainder,26u,7u);
        return;
    }
#endif
    for(unsigned n=0;n<parity_bytes;n++)remainder[n]=0;
#if defined(LINNET_N58_BCH_FAST) && !defined(LINNET_N58_BCH_WORDS)
    const uint8_t *table=byte_table(parity_bytes);
#else
    const uint8_t *polynomial=parity_bytes==13?polynomial8:polynomial16;
#endif
    for(unsigned byte=0;byte<512+metadata_bytes;byte++){
        uint8_t input=byte<512?data[byte]:metadata[byte-512];
#if defined(LINNET_N58_BCH_FAST) && !defined(LINNET_N58_BCH_WORDS)
        const uint8_t *row=table+((unsigned)remainder[0]^input)*parity_bytes;
        for(unsigned n=0;n+1<parity_bytes;n++)remainder[n]=remainder[n+1]^row[n];
        remainder[parity_bytes-1]=row[parity_bytes-1];
#else
        for(unsigned bit=0;bit<8;bit++){
            unsigned carry=(remainder[0]>>7)^((input>>(7-bit))&1u);
            for(unsigned n=0;n<parity_bytes;n++)
                remainder[n]=(uint8_t)((remainder[n]<<1)|
                    (n+1<parity_bytes?remainder[n+1]>>7:0));
            if(carry)for(unsigned n=0;n<parity_bytes;n++)remainder[n]^=polynomial[n];
        }
#endif
    }
}
bool ln_n58_bch_exact(const uint8_t *data,const uint8_t *metadata,unsigned metadata_bytes,
                      const uint8_t *parity,unsigned parity_bytes){
    if(!data||!parity||(metadata_bytes&&!metadata)||(parity_bytes!=13&&parity_bytes!=26)||
       (metadata_bytes!=0&&metadata_bytes!=10))return false;
    uint8_t remainder[26];calculate(data,metadata,metadata_bytes,remainder,parity_bytes);
    unsigned different=0;
    for(unsigned n=0;n<parity_bytes;n++)different|=remainder[n]^parity[n];
    return different==0;
}
bool ln_n58_bch_encode(const uint8_t data[512],const uint8_t *metadata,unsigned metadata_bytes,
                       uint8_t *parity,unsigned parity_bytes){
    if(!data||!parity||(metadata_bytes&&!metadata)||(parity_bytes!=13&&parity_bytes!=26)||
       (metadata_bytes!=0&&metadata_bytes!=10))return false;
    calculate(data,metadata,metadata_bytes,parity,parity_bytes);return true;
}
void ln_n58_boot_ecc(const uint8_t data[512],uint8_t parity[26]){
    calculate(data,0,0,parity,26);
}
#ifdef LINNET_N58_BCH_FAST
/* Algebraic decoding follows the published BCH construction and Massey's
 * shift-register recurrence, not another firmware implementation. Keep the
 * field workspace separate from the first 64 KiB executing reservation. */
static uint16_t field_power[16382] __attribute__((section(".dram.ecc"),aligned(32)));
static uint16_t field_log[8192] __attribute__((section(".dram.ecc"),aligned(32)));
static bool field_ready;
static bool field_init(void){
    if(field_ready)return true;
    for(unsigned n=0;n<8192;n++)field_log[n]=0xffff;
    unsigned value=1;
    for(unsigned n=0;n<8191;n++){
        if(!value||value>=8192||field_log[value]!=0xffff)return false;
        field_power[n]=field_power[n+8191]=(uint16_t)value;
        field_log[value]=(uint16_t)n;
        value<<=1;if(value&8192)value^=0x201b;
    }
    if(value!=1)return false;
    field_ready=true;return true;
}
static uint16_t multiply(uint16_t a,uint16_t b){
    return a&&b?field_power[field_log[a]+field_log[b]]:0;
}
static uint16_t divide(uint16_t a,uint16_t b){
    return a?field_power[field_log[a]+8191-field_log[b]]:0;
}
int ln_n58_bch_correct(uint8_t *data,uint8_t *metadata,unsigned metadata_bytes,
                       uint8_t *parity,unsigned parity_bytes){
    if((parity_bytes!=13&&parity_bytes!=26)||(metadata_bytes!=0&&metadata_bytes!=10))return -1;
    if(ln_n58_bch_exact(data,metadata,metadata_bytes,parity,parity_bytes))return 0;
    if(!field_init())return -1;
    unsigned limit=parity_bytes==13?8:16;
    uint8_t residual[26];calculate(data,metadata,metadata_bytes,residual,parity_bytes);
    for(unsigned n=0;n<parity_bytes;n++)residual[n]^=parity[n];
    uint16_t syndrome[32];
    for(unsigned root=1;root<=2*limit;root++){
        uint16_t value=0,x=field_power[root];
        for(unsigned n=0;n<parity_bytes;n++)for(unsigned bit=0;bit<8;bit++)
            value=multiply(value,x)^((residual[n]>>(7-bit))&1u);
        syndrome[root-1]=value;
    }
    uint16_t locator[33]={1},previous[33]={1};
    unsigned degree=0,distance=1;uint16_t discrepancy=1;
    for(unsigned n=0;n<2*limit;n++){
        uint16_t delta=syndrome[n];
        for(unsigned i=1;i<=degree;i++)delta^=multiply(locator[i],syndrome[n-i]);
        if(!delta){distance++;continue;}
        uint16_t saved[33];for(unsigned i=0;i<=2*limit;i++)saved[i]=locator[i];
        uint16_t factor=divide(delta,discrepancy);
        for(unsigned i=0;i+distance<=2*limit;i++)locator[i+distance]^=multiply(factor,previous[i]);
        if(2*degree<=n){
            degree=n+1-degree;for(unsigned i=0;i<=2*limit;i++)previous[i]=saved[i];
            discrepancy=delta;distance=1;
        }else distance++;
    }
    if(!degree||degree>limit)return -1;
    unsigned locations[16],found=0,total=512+metadata_bytes+parity_bytes;
    for(unsigned position=0;position<total*8;position++){
        uint16_t x=field_power[position?8191-position:0],value=locator[degree];
        for(unsigned i=degree;i;i--)value=multiply(value,x)^locator[i-1];
        if(!value){if(found>=degree)return -1;locations[found++]=position;}
    }
    if(found!=degree)return -1;
    for(unsigned n=0;n<found;n++){
        unsigned byte=total-1-locations[n]/8,bit=locations[n]&7u;
        if(byte<512)data[byte]^=(uint8_t)(1u<<bit);
        else if(byte<512+metadata_bytes)metadata[byte-512]^=(uint8_t)(1u<<bit);
        else parity[byte-512-metadata_bytes]^=(uint8_t)(1u<<bit);
    }
    return ln_n58_bch_exact(data,metadata,metadata_bytes,parity,parity_bytes)?(int)found:-1;
}
#endif
