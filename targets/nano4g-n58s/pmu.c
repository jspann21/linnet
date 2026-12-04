/* Linnet D1759 configuration observation. Register addresses are hardware
 * facts; neither these reads nor a candidate codec response select an audio
 * implementation. In particular register 1 at the codec address may only
 * identify a revision, so its value alone does not prove a part number. */
#include "pmu.h"
#include "hal/s5l8720/i2c.h"
#include "hal/s5l8720/timer.h"
static uint32_t phase,error,completed,success,due;
static uint8_t values[8];
static struct codec_snapshot {uint32_t phase,error,reads,valid,started,ended;uint8_t identity,values[7];} codec;
void ln_n58_pmu_init(uint32_t now){
    phase=error=completed=success=0;
    due=now;
    for(unsigned n=0;n<8;n++)values[n]=0;
    codec=(struct codec_snapshot){0};
}
bool ln_n58_pmu_discovery_pending(void){return phase<8u||codec.phase<16u;}
uint32_t ln_n58_pmu_deadline(void){return due;}
static void codec_done(uint32_t error,uint32_t now){
    codec.error=error;codec.valid=!error;codec.phase=16;codec.ended=now;
}
static bool codec_observe(uint32_t now){
    if(codec.phase>=16u)return false;
    if(!(success&128u)||values[7]!=0x69u){codec_done(64,now);return false;}
    if(codec.reads&&now-codec.started>=1000000u){codec_done(67,now);return false;}
    if((int32_t)(now-due)<0||ln_s5l8720_i2c_active())return false;
    uint8_t value=0,reg=codec.phase==0||codec.phase==15?1u:
        (uint8_t)(2u+(codec.phase-1u)%7u);
    if(!codec.reads)codec.started=now;
    bool ok=ln_s5l8720_i2c_read(0x4a,reg,&value,1);codec.reads++;
    codec.ended=ln_s5l8720_time_us();due=codec.ended+1000u;
    if(!ok){
        struct ln_s5l8720_i2c_status bus;ln_s5l8720_i2c_snapshot(&bus);
        codec_done(bus.error?bus.error:68u,codec.ended);return true;
    }
    if(codec.ended-codec.started>=1000000u){codec_done(67,codec.ended);return true;}
    if(codec.phase==0||codec.phase==15){
        if(value!=0x69u){codec_done(65,codec.ended);return true;}
        codec.identity=value;
    }else if(codec.phase<=7u)codec.values[codec.phase-1u]=value;
    else if(codec.values[codec.phase-8u]!=value){codec_done(66,codec.ended);return true;}
    if(++codec.phase==16u)codec_done(0,codec.ended);
    return true;
}
bool ln_n58_pmu_discover(uint32_t now){
    if(phase>=8u)return codec_observe(now);
    if((int32_t)(now-due)<0||ln_s5l8720_i2c_active())return false;
    static const uint8_t registers[]={0x11,0x21,0x33,0x34,0x40,0x41,0x42,0x01};
    bool ok=ln_s5l8720_i2c_read(phase==7u?0x4a:0x73,registers[phase],values+phase,1);
    struct ln_s5l8720_i2c_status bus;ln_s5l8720_i2c_snapshot(&bus);
    if(ok)success|=1u<<phase;
    else error=bus.error;
    completed++;phase++;due=now+1000u;return true;
}
void ln_n58_pmu_diagnostics(uint32_t out[14]){
    if(!out)return;
    out[0]=phase;out[1]=error;out[2]=completed;out[3]=success;
    for(unsigned n=0;n<8;n++)out[4+n]=values[n];
    struct ln_s5l8720_i2c_status bus;ln_s5l8720_i2c_snapshot(&bus);
    out[12]=!!(success&128u);out[13]=bus.restore_mask;
}
void ln_n58_codec_observation(uint32_t out[14]){
    if(!out)return;
    const uint32_t v[]={codec.phase,codec.error,codec.reads,codec.valid,codec.started,codec.ended,
        codec.identity,codec.values[0],codec.values[1],codec.values[2],codec.values[3],
        codec.values[4],codec.values[5],codec.values[6]};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
