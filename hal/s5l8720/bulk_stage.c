#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* Normal installed-OS RAM upload owner. No NAND, USB, registers, or entry code.
 * Caller must derive the canonical ready context from the live installed OS.
 * Caller owns the normal USB receive buffer and passes only retired packets. */
#include "bulk_stage.h"
#include "boot/include/linnet_boot.h"
#include "boot/include/linnet_bytes.h"
static bool span(const void*p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void*a,unsigned an,const void*b,unsigned bn){return span(a,an)&&span(b,bn)&&((uintptr_t)a+an<=(uintptr_t)b||(uintptr_t)b+bn<=(uintptr_t)a);}
static bool same(const uint8_t*a,const uint8_t*b,unsigned n){uint8_t x=0;for(unsigned i=0;i<n;i++)x|=a[i]^b[i];return !x;}
static bool fill(const uint8_t*p,unsigned n,uint8_t v){for(unsigned i=0;i<n;i++)if(p[i]!=v)return false;return true;}
extern void ln_memory_copy(void *,const void *,uint32_t);
static void copy(uint8_t*out,const uint8_t*in,unsigned n){ln_memory_copy(out,in,n);}
static bool configured(const struct ln_n58_bulk_owner*s){return span(s,sizeof(*s))&&!((uintptr_t)s&(_Alignof(struct ln_n58_bulk_owner)-1u))&&s->capacity>=192u&&s->capacity<=0x400000u&&!((uintptr_t)s->stage&31u)&&separate(s,sizeof(*s),s->stage,s->capacity)&&s->phase<=LN_N58_BULK_FAILED;}
static bool context_span(const struct ln_n58_bulk_owner*s,const uint8_t*c){return separate(s,sizeof(*s),c,LN_N58_BULK_CONTEXT)&&separate(s->stage,s->capacity,c,LN_N58_BULK_CONTEXT);}
static bool current(const struct ln_n58_bulk_owner*s,const uint8_t*c,bool ready){return ready&&context_span(s,c)&&same(s->context,c,LN_N58_BULK_CONTEXT);}
static bool fail(struct ln_n58_bulk_owner*s,unsigned error){s->phase=LN_N58_BULK_FAILED;s->error=error;return false;}
bool ln_n58_bulk_init(struct ln_n58_bulk_owner*s,uint8_t*stage,uint32_t capacity){
 if(!span(s,sizeof(*s))||((uintptr_t)s&(_Alignof(struct ln_n58_bulk_owner)-1u))||capacity<192u||capacity>0x400000u||((uintptr_t)stage&31u)||!separate(s,sizeof(*s),stage,capacity)||s->stage||s->capacity)return false;
 *s=(struct ln_n58_bulk_owner){.stage=stage,.capacity=capacity};return true;
}
bool ln_n58_bulk_begin(struct ln_n58_bulk_owner*s,const uint8_t*w,const uint8_t*c,bool ready){
 if(!configured(s)||s->phase==LN_N58_BULK_CONSUMED||!ready||!context_span(s,c)||!separate(s,sizeof(*s),w,256)||!separate(s->stage,s->capacity,w,256)||!separate(w,256,c,LN_N58_BULK_CONTEXT)||
    !same(w,(const uint8_t*)"LNN4BST1",8)||ln_read_le32(w+8)!=1u||ln_read_le32(w+12)<192u||ln_read_le32(w+12)>s->capacity||!same(w+16,c,LN_N58_BULK_CONTEXT)||
    fill(w+176,32,0)||fill(w+176,32,255)||fill(w+212,16,0)||fill(w+212,16,255)||!fill(w+244,8,0)||ln_crc32(w,252)!=ln_read_le32(w+252))return false;
 if(s->phase==LN_N58_BULK_IDLE?!fill(w+228,16,0):(!same(w+228,s->nonce,16)||same(w+212,s->nonce,16)))return false;
 s->phase=LN_N58_BULK_RECEIVING;s->error=0;s->size=ln_read_le32(w+12);s->received=0;s->expected_crc=ln_read_le32(w+208);s->crc=UINT32_MAX;
 copy(s->context,c,LN_N58_BULK_CONTEXT);copy(s->sha,w+176,32);copy(s->nonce,w+212,16);ln_sha256_init(&s->rolling);return true;
}
bool ln_n58_bulk_append(struct ln_n58_bulk_owner*s,const uint8_t*w,uint32_t packet_crc,const uint8_t*c,bool ready){
 if(!configured(s)||s->phase!=LN_N58_BULK_RECEIVING||!context_span(s,c)||!separate(s,sizeof(*s),w,LN_N58_BULK_PACKET_BYTES)||!separate(s->stage,s->capacity,w,LN_N58_BULK_PACKET_BYTES)||!separate(w,LN_N58_BULK_PACKET_BYTES,c,LN_N58_BULK_CONTEXT))return false;
 if(!current(s,c,ready))return fail(s,1);
 if(!same(w,(const uint8_t*)"LNN4BSC1",8)||!same(w+8,s->nonce,16))return false;
 if(s->size<192u||s->size>s->capacity||s->received>=s->size)return fail(s,2);
 uint32_t take=s->size-s->received;if(take>LN_N58_BULK_DATA)take=LN_N58_BULK_DATA;
 if(ln_read_le32(w+24)!=s->received||ln_read_le32(w+28)!=take||ln_crc32(w,LN_N58_BULK_PACKET_BYTES)!=packet_crc||!fill(w+LN_N58_BULK_HEADER+take,LN_N58_BULK_DATA-take,0))return fail(s,3);
 copy(s->stage+s->received,w+LN_N58_BULK_HEADER,take);ln_sha256_update(&s->rolling,w+LN_N58_BULK_HEADER,take);s->crc=ln_crc32_update(s->crc,w+LN_N58_BULK_HEADER,take);s->received+=take;
 if(s->received==s->size){uint8_t digest[32];ln_sha256_finish(&s->rolling,digest);if(~s->crc!=s->expected_crc||!same(digest,s->sha,32))return fail(s,4);s->phase=LN_N58_BULK_COMPLETE;}
 return true;
}
bool ln_n58_bulk_status(const struct ln_n58_bulk_owner*s,const uint8_t*c,bool ready,uint8_t*out){
 if(!configured(s)||!context_span(s,c)||!separate(s,sizeof(*s),out,256)||!separate(s->stage,s->capacity,out,256)||!separate(c,LN_N58_BULK_CONTEXT,out,256))return false;
 for(unsigned i=0;i<256;i++)out[i]=0;copy(out,(const uint8_t*)"LNN4BSS1",8);ln_write_le32(out+8,1);ln_write_le32(out+12,256);
 ln_write_le32(out+16,s->phase);ln_write_le32(out+20,s->error);ln_write_le32(out+24,s->size);ln_write_le32(out+28,s->received);
 copy(out+32,s->phase==LN_N58_BULK_IDLE?c:s->context,LN_N58_BULK_CONTEXT);copy(out+192,s->nonce,16);copy(out+208,s->sha,32);ln_write_le32(out+240,s->expected_crc);ln_write_le32(out+244,~s->crc);
 ln_write_le32(out+248,1u|(ready?2u:0u)|(current(s,c,ready)?4u:0u)|(s->phase==LN_N58_BULK_COMPLETE?8u:0u)|(s->phase==LN_N58_BULK_CONSUMED?16u:0u));ln_write_le32(out+252,ln_crc32(out,252));return true;
}
bool ln_n58_bulk_consume(struct ln_n58_bulk_owner*s,const uint8_t*nonce,uint32_t size,const uint8_t*sha,const uint8_t*c,bool ready,bool(*accept)(void*,const uint8_t*,uint32_t),void*context,void(*progress)(void*)){
 if(!configured(s)||s->phase!=LN_N58_BULK_COMPLETE||!accept||!context_span(s,c)||!separate(s,sizeof(*s),nonce,16)||!separate(s,sizeof(*s),sha,32)||!separate(s->stage,s->capacity,nonce,16)||!separate(s->stage,s->capacity,sha,32)||!same(nonce,s->nonce,16)||size!=s->size||!same(sha,s->sha,32))return false;
 if(!current(s,c,ready)||s->size<192u||s->size>s->capacity||s->received!=s->size)return fail(s,5);
 s->phase=LN_N58_BULK_CONSUMED;
 uint8_t digest[32];struct ln_sha256 hash;ln_sha256_init(&hash);ln_sha256_update_progress(&hash,s->stage,s->size,progress,context);ln_sha256_finish(&hash,digest);
 if(!same(digest,s->sha,32)||ln_crc32(s->stage,s->size)!=s->expected_crc)return fail(s,6);
 s->phase=LN_N58_BULK_CONSUMED;if(!accept(context,s->stage,s->size)){s->error=7;return false;}return true;
}

#endif
