#include "native_wal_media.h"
#include "media_page.h"
#include "bch.h"
#include "boot/include/linnet_bytes.h"
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
bool ln_n58_wal_media_erased(const uint8_t *raw,unsigned bytes){
    /* CPU RAM only. Copy into aligned words without aliasing typed storage
     * or reading past the physical span. A positive result checks every bit. */
    if(!((uintptr_t)raw&3u)){
        raw=__builtin_assume_aligned(raw,4);
        while(bytes>=16u){
            uint32_t words[4];
            __builtin_memcpy(words,raw,sizeof(words));
            if((words[0]&words[1]&words[2]&words[3])!=UINT32_MAX)return false;
            raw+=sizeof(words);bytes-=sizeof(words);
        }
        while(bytes>=4u){
            uint32_t word;
            __builtin_memcpy(&word,raw,sizeof(word));
            if(word!=UINT32_MAX)return false;
            raw+=sizeof(word);bytes-=sizeof(word);
        }
    }
    for(unsigned n=0;n<bytes;n++)if(raw[n]!=255u)return false;
    return true;
}
#endif
static bool geometry(unsigned bytes,unsigned parity){
    return (bytes==4224u||bytes==4314u)&&(parity==13u||parity==26u)&&10u+8u*(512u+parity)<=bytes;
}
int ln_n58_wal_media_data_readback(uint8_t *raw,const uint8_t *expected,unsigned bytes,unsigned parity){
    if(!geometry(bytes,parity)||!separate(raw,bytes,expected,bytes)||expected[8]!=255u||
       (expected[9]!=0xb1u&&expected[9]!=0x41u))return -1;
    bool exact=ln_bytes_equal(raw,expected,bytes)!=0;
    if(exact)return 0;
#ifdef LINNET_N58_BCH_FAST
    unsigned corrected=0;
    for(unsigned sector=0;sector<8u;sector++){
        unsigned offset=10u+sector*(512u+parity);
        int bits=ln_n58_bch_correct(raw+offset+parity,raw,sector?0u:10u,raw+offset,parity);
        if(bits<0||(corrected+=(unsigned)bits)>1u)return -1;
    }
    if(!ln_bytes_equal(raw,expected,bytes))return -1;
    return (int)corrected;
#else
    return -1;
#endif
}
static bool magic(enum ln_n58_wal_media_kind kind,const uint8_t *data){
    const char *s=kind==LN_N58_WAL_MEDIA_LEASE?"LNN4WLS1":kind==LN_N58_WAL_MEDIA_HEAD?"LNN4WHD1":"LNN4WBF1";
    for(unsigned j=0;j<8;j++)if(data[j]!=(uint8_t)s[j])return false;return true;
}
bool ln_n58_wal_media_encode(enum ln_n58_wal_media_kind kind,const uint8_t *data,
    uint32_t lpn,uint32_t sequence,unsigned bytes,unsigned parity,uint8_t *raw){
    if(!geometry(bytes,parity)||!separate(raw,bytes,data,4096)||
       kind<LN_N58_WAL_MEDIA_LEASE||kind>LN_N58_WAL_MEDIA_DATA)return false;
    if(kind!=LN_N58_WAL_MEDIA_DATA&&!magic(kind,data))return false;
    if(kind==LN_N58_WAL_MEDIA_DATA&&(lpn==UINT32_MAX||!sequence||sequence==UINT32_MAX))return false;
    uint8_t meta[10];for(unsigned j=0;j<10;j++)meta[j]=255;
    if(kind==LN_N58_WAL_MEDIA_DATA){ln_write_le32(meta,lpn);ln_write_le32(meta+4,sequence);meta[9]=0xb1;}
    else meta[9]=kind==LN_N58_WAL_MEDIA_LEASE?0xb2u:kind==LN_N58_WAL_MEDIA_HEAD?0xb3u:0xb4u;
    return ln_n58_media_page_encode(data,meta,parity,raw,bytes);
}
enum ln_n58_wal_media_kind ln_n58_wal_media_decode(uint8_t *raw,unsigned bytes,unsigned parity,
    uint8_t *data,unsigned *corrected){
    if(!geometry(bytes,parity)||((uintptr_t)corrected&3u)||!separate(raw,bytes,data,4096)||
       !separate(raw,bytes,corrected,sizeof(*corrected))||!separate(data,4096,corrected,sizeof(*corrected)))return LN_N58_WAL_MEDIA_UNREADABLE;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    bool blank=ln_n58_wal_media_erased(raw,bytes);
#else
    bool blank=true;for(unsigned j=0;j<bytes;j++)if(raw[j]!=255u){blank=false;break;}
#endif
    if(blank){*corrected=0;return LN_N58_WAL_MEDIA_FF;}
    int bits=ln_n58_media_page_decode(raw,bytes,parity,true,data);
    if(bits<0)return LN_N58_WAL_MEDIA_UNREADABLE;
    *corrected=(unsigned)bits;
    if(raw[8]!=255u)return LN_N58_WAL_MEDIA_OTHER;
    if(raw[9]==0xb1u)return LN_N58_WAL_MEDIA_DATA;
    enum ln_n58_wal_media_kind kind=raw[9]==0xb2u?LN_N58_WAL_MEDIA_LEASE:
        raw[9]==0xb3u?LN_N58_WAL_MEDIA_HEAD:raw[9]==0xb4u?LN_N58_WAL_MEDIA_SNAPSHOT:LN_N58_WAL_MEDIA_OTHER;
    if(kind==LN_N58_WAL_MEDIA_OTHER)return kind;
    for(unsigned j=0;j<9;j++)if(raw[j]!=255u)return LN_N58_WAL_MEDIA_OTHER;
    return magic(kind,data)?kind:LN_N58_WAL_MEDIA_OTHER;
}
