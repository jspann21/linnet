/* Original orientation policy from N58 six-pose observations and LIS302DL
 * normal +/-2g units. Do not classify a moving sensor or a single fresh sample
 * as a rotation. Presentation and persisted rotation lock are separate owners. */
#include "orientation.h"
static unsigned magnitude(int value){return (unsigned)(value<0?-value:value);}
static void abandon(struct ln_n58_orientation_state *s){s->have_candidate=false;s->candidate_samples=0;}
void ln_n58_orientation_init(struct ln_n58_orientation_state *s){
    if(s)*s=(struct ln_n58_orientation_state){.current=LN_N58_UPRIGHT,.face=LN_N58_FACE_UNKNOWN};
}
void ln_n58_orientation_lock(struct ln_n58_orientation_state *s,bool locked){
    if(!s)return;
    if(s->locked!=(uint32_t)locked){s->locked=locked;abandon(s);}
}
bool ln_n58_orientation_sample(struct ln_n58_orientation_state *s,uint32_t now,
                                uint32_t timestamp,const int8_t xyz[3],bool valid){
    if(!s)return false;
    if(!valid||!xyz||now-timestamp>100000u){
        s->face=LN_N58_FACE_UNKNOWN;s->rejected++;s->have_sample=false;abandon(s);return false;
    }
    if(s->have_sample&&timestamp==s->last_sample)return false;
    if(s->have_sample&&timestamp-s->last_sample>60000u)abandon(s);
    s->last_sample=timestamp;s->have_sample=true;s->samples++;
    unsigned x=magnitude(xyz[0]),y=magnitude(xyz[1]),z=magnitude(xyz[2]);
    unsigned squared=x*x+y*y+z*z,edge=x>y?x:y;
    /* Roughly 1g, with broad part tolerance; reject free fall and impacts.
     * No floating point, angle approximation, or per-unit constants. */
    if(squared<32u*32u||squared>85u*85u){
        s->face=LN_N58_FACE_UNKNOWN;s->rejected++;abandon(s);return false;
    }
    /* Use gravity projected onto the display plane. Requiring X/Y to exceed
     * Z rejects a normal backward reading tilt. Near-flat entry/exit have
     * separate thresholds so a resting device retains its last orientation
     * until it is lifted far enough to provide a useful in-plane direction. */
    bool flat=s->face==LN_N58_FACE_UP||s->face==LN_N58_FACE_DOWN;
    if(z>=40u&&edge<=(flat?23u:18u)){
        s->face=xyz[2]>0?LN_N58_FACE_UP:LN_N58_FACE_DOWN;abandon(s);return false;
    }
    s->face=LN_N58_FACE_EDGE;
    unsigned separation=(edge+3u)/4u;if(separation<8u)separation=8u;
    if(s->locked||edge<24u||(x>y?x-y:y-x)<separation){abandon(s);return false;}
    unsigned candidate=x>y?(xyz[0]<0?LN_N58_WHEEL_LEFT:LN_N58_WHEEL_RIGHT):
        (xyz[1]>0?LN_N58_UPRIGHT:LN_N58_INVERTED);
    if(candidate==s->current){abandon(s);return false;}
    if(!s->have_candidate||s->candidate!=candidate){
        s->candidate=candidate;s->candidate_since=timestamp;s->candidate_samples=1;s->have_candidate=true;
        return false;
    }
    s->candidate_samples++;
    if(timestamp-s->candidate_since<250000u||s->candidate_samples<8u)return false;
    s->current=candidate;s->changes++;abandon(s);return true;
}
