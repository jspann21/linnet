#include "packed_runtime.h"
static bool pass(const uint8_t *source,unsigned stored,uint8_t *out,unsigned expanded,bool write){
    unsigned read=0,produced=0;
    while(produced<expanded){
        if(read>=stored)return false;
        unsigned flags=source[read++];
        for(unsigned token=0;token<8;token++,flags>>=1){
            if(produced==expanded)return !flags&&read==stored;
            if(flags&1u){
                if(read>=stored)return false;
                if(write)out[produced]=source[read];
                read++;produced++;
            }else{
                if(stored-read<2u)return false;
                unsigned word=source[read]|((unsigned)source[read+1]<<8);read+=2;
                unsigned distance=(word&4095u)+1u,length=(word>>12)+3u;
                if(distance>produced||length>expanded-produced)return false;
                if(write)for(unsigned n=0;n<length;n++)out[produced+n]=out[produced+n-distance];
                produced+=length;
            }
        }
    }
    return read==stored;
}
bool ln_n58_runtime_unpack(const uint8_t *source,unsigned stored,uint8_t *output,unsigned expanded){
    uintptr_t a=(uintptr_t)source,b=(uintptr_t)output;
    if(!a||!b||!stored||stored>0xffb0u||!expanded||expanded>0xffb0u||
       a>UINTPTR_MAX-stored||b>UINTPTR_MAX-expanded||!(a+stored<=b||b+expanded<=a))return false;
    /* Validate the complete token graph and both bounds before the first store.
     * Source must remain exclusively owned and immutable across both passes. */
    return pass(source,stored,output,expanded,false)&&pass(source,stored,output,expanded,true);
}
