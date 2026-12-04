/* Native Nano SHA-256. Keep the public state, padding and progress behavior
 * identical to boot/src/sha256.c. Only compression differs on this target. */
#include "boot/include/sha256.h"
#include "targets/nano4g-n58s/bootstrap/storage_timing.h"
struct ln_n58_storage_time ln_n58_sha256_time;
uint32_t ln_n58_sha256_bytes;
#if !defined(LINNET_IMAGE_OS) || !defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE)
#error native SHA-256 requires the installed Nano storage OS
#endif
void ln_n58_sha256_compress_armv6(struct ln_sha256 *,const uint8_t *);
void ln_sha256_init(struct ln_sha256 *s) {
    static const uint32_t initial[8]={0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    for(unsigned i=0;i<8;++i)s->words[i]=initial[i];
    s->bytes=0;s->used=0;
}
void ln_sha256_update(struct ln_sha256 *s,const uint8_t *bytes,size_t size) {
    uint32_t timed_begin=ln_time_us(),timed_bytes=(uint32_t)size;

    s->bytes+=size;
    while(size) {
        /* Full blocks need no staging copy. Byte loads in compress preserve
         * support for callers whose input is not word-aligned. */
        if(!s->used&&size>=64u){ln_n58_sha256_compress_armv6(s,bytes);bytes+=64u;size-=64u;continue;}
        size_t n=64u-s->used;if(n>size)n=size;
        for(size_t i=0;i<n;++i)s->block[s->used+i]=bytes[i];
        s->used+=(uint32_t)n;bytes+=n;size-=n;
        if(s->used==64u){ln_n58_sha256_compress_armv6(s,s->block);s->used=0;}
    }

    ln_n58_sha256_bytes+=timed_bytes;ln_n58_storage_time_add(&ln_n58_sha256_time,timed_begin);
}
void ln_sha256_update_progress(struct ln_sha256 *s,const uint8_t *bytes,size_t size,
    void (*progress)(void *),void *context){
    if(!progress){ln_sha256_update(s,bytes,size);return;}
    while(size){
        size_t n=size>4096u?4096u:size;
        ln_sha256_update(s,bytes,n);bytes+=n;size-=n;progress(context);
    }
}
void ln_sha256_finish(struct ln_sha256 *s,uint8_t digest[32]) {
    uint32_t timed_begin=ln_time_us();

    uint64_t bits=s->bytes*8u;
    s->block[s->used++]=0x80;
    if(s->used>56){while(s->used<64)s->block[s->used++]=0;ln_n58_sha256_compress_armv6(s,s->block);s->used=0;}
    while(s->used<56)s->block[s->used++]=0;
    for(unsigned i=0;i<8;++i){s->block[63-i]=(uint8_t)bits;bits>>=8;}
    ln_n58_sha256_compress_armv6(s,s->block);
    for(unsigned i=0;i<32;++i)digest[i]=(uint8_t)(s->words[i/4]>>(24u-8u*(i%4)));

    ln_n58_storage_time_add(&ln_n58_sha256_time,timed_begin);
}
