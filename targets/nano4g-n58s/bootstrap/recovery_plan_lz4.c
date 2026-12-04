#include "recovery_plan_lz4.h"
static bool extend(const uint8_t *source,unsigned stored,unsigned *cursor,
    unsigned *length,unsigned limit){
    unsigned value;
    do{
        if(*cursor==stored)return false;
        value=source[(*cursor)++];
        if(*length>limit||value>limit-*length)return false;
        *length+=value;
    }while(value==255u);
    return true;
}
static bool pass(const uint8_t *source,unsigned stored,uint8_t *output,
    unsigned expanded,bool write){
    unsigned cursor=0,produced=0;
    while(cursor<stored){
        unsigned token=source[cursor++],literal=token>>4;
        if(literal>expanded-produced)return false;
        if(literal==15u&&!extend(source,stored,&cursor,&literal,expanded-produced))return false;
        if(literal>stored-cursor)return false;
        if(write)for(unsigned n=0;n<literal;n++)output[produced+n]=source[cursor+n];
        cursor+=literal;produced+=literal;
        if(cursor==stored)return produced==expanded&&!(token&15u);
        if(stored-cursor<2u)return false;
        unsigned distance=source[cursor]|((unsigned)source[cursor+1u]<<8);
        cursor+=2u;
        if(!distance||distance>produced)return false;
        unsigned length=(token&15u)+4u;
        if(length>expanded-produced)return false;
        if((token&15u)==15u&&!extend(source,stored,&cursor,&length,expanded-produced))return false;
        if(write)for(unsigned n=0;n<length;n++)output[produced+n]=output[produced+n-distance];
        produced+=length;
    }
    return false;
}
bool ln_n58_recovery_plan_unpack(const uint8_t *source,unsigned stored,
    uint8_t *output,unsigned expanded){
    uintptr_t a=(uintptr_t)source,b=(uintptr_t)output;
    if(!a||!b||!stored||stored>LN_N58_PLAN_STORED_MAX||
       !expanded||expanded>LN_N58_PLAN_EXPANDED_MAX||
       a>UINTPTR_MAX-stored||b>UINTPTR_MAX-expanded||
       !(a+stored<=b||b+expanded<=a))return false;
    return pass(source,stored,output,expanded,false)&&
        pass(source,stored,output,expanded,true);
}


/* Emit a bounded raw LZ4 block so the native writer can persist a complete
 * checkpoint in the mirrored boot tails. The existing decoder verifies it. */
struct compressor {
    uint8_t *data;
    unsigned size,used;
};

static bool put(struct compressor *out,unsigned value){
    if(out->used==out->size)return false;
    out->data[out->used++]=(uint8_t)value;
    return true;
}

static bool extended(struct compressor *out,unsigned count){
    while(count>=255u){
        if(!put(out,255u))return false;
        count-=255u;
    }
    return put(out,count);
}

static bool sequence(struct compressor *out,const uint8_t *source,unsigned literals,
    unsigned distance,unsigned match){
    unsigned high=literals<15u?literals:15u,low=match<15u?match:15u;
    if(!put(out,(high<<4)|low)||(literals>=15u&&!extended(out,literals-15u))||
       literals>out->size-out->used)return false;
    for(unsigned n=0;n<literals;n++)out->data[out->used++]=source[n];
    if(!distance)return true;
    return put(out,distance&255u)&&put(out,distance>>8)&&
        (match<15u||extended(out,match-15u));
}

static uint32_t word(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}

static bool separated(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x&&y&&x<=UINTPTR_MAX-an&&y<=UINTPTR_MAX-bn&&(x+an<=y||y+bn<=x);
}

unsigned ln_n58_recovery_plan_pack(const uint8_t *source,unsigned bytes,
    uint8_t *destination,unsigned capacity,uint32_t table[LN_N58_PLAN_PACK_SLOTS]){
    const unsigned table_bytes=LN_N58_PLAN_PACK_SLOTS*sizeof(*table);
    if(!bytes||bytes>LN_N58_PLAN_EXPANDED_MAX||!capacity||capacity>LN_N58_PLAN_STORED_MAX||
       ((uintptr_t)table&3u)||!separated(source,bytes,destination,capacity)||
       !separated(source,bytes,table,table_bytes)||!separated(destination,capacity,table,table_bytes))
        return 0;
    for(unsigned i=0;i<LN_N58_PLAN_PACK_SLOTS;i++)table[i]=UINT32_MAX;
    struct compressor out={.data=destination,.size=capacity};
    unsigned start=0,pos=0;
    while(bytes-pos>=12u){
        uint32_t value=word(source+pos);
        unsigned key=(value*2654435761u)>>18,previous=table[key];
        table[key]=pos;
        if(previous==UINT32_MAX||pos-previous>65535u||word(source+previous)!=value){
            pos++;
            continue;
        }
        unsigned length=4;
        while(pos+length<bytes-5u&&source[previous+length]==source[pos+length])length++;
        if(!sequence(&out,source+start,pos-start,pos-previous,length-4u))return 0;
        pos+=length;
        start=pos;
    }
    return sequence(&out,source+start,bytes-start,0,0)?out.used:0;
}
