/* Exact BCH for isolated SRAM maintenance. The 16-entry nibble tables are
 * format constants derived from the GF(2^13) generators in bch.c. Two nibble
 * steps equal its eight bit steps; inputs and alias behavior are unchanged.
 * This profile adds no error correction or NAND ownership authority. */
#include "bch.h"
#if defined(LINNET_N58_BCH_FAST) || defined(LINNET_N58_SDRAM_RUNTIME)
#error "SRAM exact BCH is separate from the SDRAM correction profile"
#endif
static const uint8_t exact_table13[16][13]={
    {0,0,0,0,0,0,0,0,0,0,0,0,0},
    {21,249,20,224,123,12,19,135,65,197,196,251,35},
    {43,242,41,192,246,24,39,14,131,139,137,246,70},
    {62,11,61,32,141,20,52,137,194,78,77,13,101},
    {87,228,83,129,236,48,78,29,7,23,19,236,140},
    {66,29,71,97,151,60,93,154,70,210,215,23,175},
    {124,22,122,65,26,40,105,19,132,156,154,26,202},
    {105,239,110,161,97,36,122,148,197,89,94,225,233},
    {175,200,167,3,216,96,156,58,14,46,39,217,24},
    {186,49,179,227,163,108,143,189,79,235,227,34,59},
    {132,58,142,195,46,120,187,52,141,165,174,47,94},
    {145,195,154,35,85,116,168,179,204,96,106,212,125},
    {248,44,244,130,52,80,210,39,9,57,52,53,148},
    {237,213,224,98,79,92,193,160,72,252,240,206,183},
    {211,222,221,66,194,72,245,41,138,178,189,195,210},
    {198,39,201,162,185,68,230,174,203,119,121,56,241}
};
static const uint8_t exact_table26[16][26]={
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {203,190,63,13,190,197,99,181,251,32,255,7,247,170,69,255,2,111,179,120,166,1,205,208,253,209},
    {92,194,65,22,195,79,164,222,13,97,1,8,24,254,206,1,6,176,213,137,234,2,86,113,6,115},
    {151,124,126,27,125,138,199,107,246,65,254,15,239,84,139,254,4,223,102,241,76,3,155,161,251,162},
    {185,132,130,45,134,159,73,188,26,194,2,16,49,253,156,2,13,97,171,19,212,4,172,226,12,230},
    {114,58,189,32,56,90,42,9,225,226,253,23,198,87,217,253,15,14,24,107,114,5,97,50,241,55},
    {229,70,195,59,69,208,237,98,23,163,3,24,41,3,82,3,11,209,126,154,62,6,250,147,10,149},
    {46,248,252,54,251,21,142,215,236,131,252,31,222,169,23,252,9,190,205,226,152,7,55,67,247,68},
    {184,183,59,86,179,251,240,205,206,164,251,39,148,81,125,251,24,172,229,95,14,8,148,20,228,29},
    {115,9,4,91,13,62,147,120,53,132,4,32,99,251,56,4,26,195,86,39,168,9,89,196,25,204},
    {228,117,122,64,112,180,84,19,195,197,250,47,140,175,179,250,30,28,48,214,228,10,194,101,226,110},
    {47,203,69,77,206,113,55,166,56,229,5,40,123,5,246,5,28,115,131,174,66,11,15,181,31,191},
    {1,51,185,123,53,100,185,113,212,102,249,55,165,172,225,249,21,205,78,76,218,12,56,246,232,251},
    {202,141,134,118,139,161,218,196,47,70,6,48,82,6,164,6,23,162,253,52,124,13,245,38,21,42},
    {93,241,248,109,246,43,29,175,217,7,248,63,189,82,47,248,19,125,155,197,48,14,110,135,238,136},
    {150,79,199,96,72,238,126,26,34,39,7,56,74,248,106,7,17,18,40,189,150,15,163,87,19,89}
};
static void calculate(const uint8_t *data,const uint8_t *metadata,unsigned metadata_bytes,
 uint8_t *remainder,unsigned parity_bytes){
 for(unsigned n=0;n<parity_bytes;n++)remainder[n]=0;
 const uint8_t *table=parity_bytes==13?&exact_table13[0][0]:&exact_table26[0][0];
 for(unsigned byte=0;byte<512+metadata_bytes;byte++){
  uint8_t input=byte<512?data[byte]:metadata[byte-512];
  for(unsigned nibble=0;nibble<2u;nibble++){
   const uint8_t *row=table+((remainder[0]>>4)^((input>>(4u-4u*nibble))&15u))*parity_bytes;
   for(unsigned n=0;n+1<parity_bytes;n++)remainder[n]=(uint8_t)((remainder[n]<<4)|(remainder[n+1]>>4))^row[n];
   remainder[parity_bytes-1]=(uint8_t)(remainder[parity_bytes-1]<<4)^row[parity_bytes-1];
  }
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
