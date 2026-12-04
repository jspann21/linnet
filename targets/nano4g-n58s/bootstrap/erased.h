#ifndef LINNET_N58_ERASED_H
#define LINNET_N58_ERASED_H
#include <stdbool.h>
#include <stdint.h>

/* Pure memory check after the caller's completed read. Check every byte,
 * including unaligned prefixes and physical-page tails. The explicit copies
 * permit aligned word loads without imposing an aliasing type on DMA bytes. */
static inline bool ln_n58_erased_bytes(const uint8_t *p,unsigned bytes){
    while(bytes&&((uintptr_t)p&3u)){
        if(*p++!=255u)return false;
        bytes--;
    }
    while(bytes>=16u){
        uint32_t words[4];
        __builtin_memcpy(words,__builtin_assume_aligned(p,4),16);
        if((words[0]&words[1]&words[2]&words[3])!=UINT32_MAX)return false;
        p+=16;bytes-=16;
    }
    while(bytes>=4u){
        uint32_t word;
        __builtin_memcpy(&word,__builtin_assume_aligned(p,4),4);
        if(word!=UINT32_MAX)return false;
        p+=4;bytes-=4;
    }
    while(bytes--){if(*p++!=255u)return false;}
    return true;
}
#endif
