/* Original CPU-only frame transform. Sensor classification and immutable panel
 * publication have separate owners; no controller orientation register changes
 * or DMA aliases are involved. Face-up/down retains the last accepted pose. */
#include "orientation_frame.h"
#include "orientation.h"
bool ln_n58_orientation_frame_damage(const uint16_t *source,uint16_t *destination,unsigned pose,
    struct ln_n58_frame_damage *damage){
    uintptr_t from=(uintptr_t)source,to=(uintptr_t)destination;
    const uint32_t bytes=76800u*2u;
    if(!source||!destination||pose>LN_N58_WHEEL_RIGHT||((from|to)&1u)||
       from>UINTPTR_MAX-bytes||to>UINTPTR_MAX-bytes||
       (from<to+bytes&&to<from+bytes))return false;
    if(damage){
        unsigned left=240u,top=320u,right=0,bottom=0;
        if(pose==LN_N58_UPRIGHT&&!((from|to)&3u)
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
           &&false
#endif
           ){
            /* Both CPU snapshots are aligned and disjoint. Compare two
             * pixels per load and publish bounds once per changed row.
             * The halfword tests retain the exact physical damage box. */
            typedef uint32_t frame_word __attribute__((may_alias));
            const frame_word *src=(const frame_word *)(const void *)source;
            frame_word *dst=(frame_word *)(void *)destination;
            for(unsigned y=0;y<320u;y++){
                unsigned first_pair=120u,last_pair=0;uint32_t first_mask=0,last_mask=0;
                for(unsigned pair=0;pair<120u;pair++){
                    unsigned at=y*120u+pair;uint32_t pixel=src[at],difference=dst[at]^pixel;
                    if(!difference)continue;
                    dst[at]=pixel;
                    if(first_pair==120u){first_pair=pair;first_mask=difference;}
                    last_pair=pair;last_mask=difference;
                }
                if(first_pair<120u){
                    unsigned row_left=first_pair*2u+((first_mask&0xffffu)?0u:1u);
                    unsigned row_right=last_pair*2u+((last_mask>>16)?2u:1u);
                    if(row_left<left)left=row_left;if(row_right>right)right=row_right;
                    if(y<top)top=y;bottom=y+1u;
                }
            }
        }else for(unsigned y=0;y<320u;y++)for(unsigned x=0;x<240u;x++){
            unsigned at=y*240u+x,from_at=at;
            if(pose==LN_N58_INVERTED)from_at=76799u-at;
            else if(pose==LN_N58_WHEEL_LEFT)from_at=x*320u+319u-y;
            else if(pose==LN_N58_WHEEL_RIGHT)from_at=(239u-x)*320u+y;
            uint16_t pixel=source[from_at];
            if(destination[at]!=pixel){
                if(x<left)left=x;if(y<top)top=y;
                if(x>=right)right=x+1u;if(y>=bottom)bottom=y+1u;
                destination[at]=pixel;
            }
        }
        *damage=left<right?(struct ln_n58_frame_damage){left,top,right-left,bottom-top}:
            (struct ln_n58_frame_damage){0};
    }else if(pose==LN_N58_UPRIGHT){
        for(unsigned n=0;n<76800;n++)destination[n]=source[n];
    }else if(pose==LN_N58_INVERTED){
        for(unsigned n=0;n<76800;n++)destination[n]=source[76799u-n];
    }else{
        for(unsigned y=0;y<320;y++){
            uint16_t *row=destination+y*240u;
            if(pose==LN_N58_WHEEL_LEFT){
                for(unsigned x=0;x<240;x++)row[x]=source[x*320u+319u-y];
            }else{
                for(unsigned x=0;x<240;x++)row[x]=source[(239u-x)*320u+y];
            }
        }
    }
    return true;
}
bool ln_n58_orientation_frame(const uint16_t *source,uint16_t *destination,unsigned pose){
    return ln_n58_orientation_frame_damage(source,destination,pose,0);
}
