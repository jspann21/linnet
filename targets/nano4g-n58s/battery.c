/* Original bounded D1759 VBAT lifecycle. Hardware facts: ADCCTL 0x40,
 * enable bit6, start bit4, battery mux4; result low2 at0x41, high8 at0x42.
 * Nominal transfer is 2500+raw*2000/1023 mV. No charger/rail registers change.
 * Only idle ADC controls 0/0x40 are admitted; an inherited conversion or
 * unknown mux is never stopped or adopted. Publication follows exact saved
 * control readback, including the inherited disabled state. */
#include "battery.h"
#include "hal/s5l8720/i2c.h"
enum {BASE,START,WAIT,DATA,RESTORE,VERIFY,STOP};
static uint32_t phase,error,due,began,sampled,attempts,samples,discarded,failures,streak,restores,cleanup,last_service;
static uint16_t candidate,raw,mv;
static uint8_t saved,current;
static bool owned,valid;
static bool read_control(void){return ln_s5l8720_i2c_read(0x73,0x40,&current,1);}
static bool write_control(uint8_t value){return ln_s5l8720_i2c_write(0x73,0x40,&value,1);}
static void failed(uint32_t reason,uint32_t now){
    error=reason;valid=false;failures++;streak++;due=now+1000u;
    if(owned){phase=RESTORE;cleanup=0;}
    else{phase=streak>=3u?STOP:BASE;due=now+1000000u;}
}
void ln_n58_battery_init(uint32_t now){
    if(owned)return;
    phase=BASE;error=began=sampled=attempts=samples=discarded=failures=streak=restores=cleanup=0;
    candidate=raw=mv=0;saved=current=0;owned=valid=false;due=last_service=now;
}
bool ln_n58_battery_pending(void){return phase!=STOP;}
bool ln_n58_battery_busy(void){return owned||(phase!=BASE&&phase!=STOP);}
uint32_t ln_n58_battery_deadline(void){return due;}
bool ln_n58_battery_poll(uint32_t now){
    if(phase==STOP||(int32_t)(now-due)<0)return false;
    uint32_t gap=now-last_service;last_service=now;
    /* A foreground storage stall invalidates the conversion observation,
     * rather than proving an ADC fault. Cleanup is still mandatory. */
    if(owned&&(phase==WAIT||phase==DATA)&&gap>=20000u){
        discarded++;error=76;valid=false;phase=RESTORE;cleanup=0;
    }
    /* An ambiguous failed I2C write still owns the ADC baseline. Recover the
     * bus separately; do not issue a second transfer in this service slice. */
    if(ln_s5l8720_i2c_active()){
        if(++cleanup>3u||!ln_s5l8720_i2c_recover()){
            if(cleanup>=3u){phase=STOP;error=72;valid=false;}
        }
        due=now+1000u;return false;
    }
    due=now+1000u;
    if(phase==BASE){
        error=0;
        if(!read_control()){failed(64,now);return false;}
        if(current!=0&&current!=0x40){failed(65,now);return false;}
        saved=current;began=now;phase=START;return false;
    }
    if(phase==START){
        if(now-began>=100000u){discarded++;phase=BASE;return false;}
        attempts++;owned=true;began=now;
        if(!write_control(0x54)){failed(66,now);return false;}
        phase=WAIT;return false;
    }
    if((phase==WAIT||phase==DATA)&&now-began>=100000u){
        discarded++;failed(67,now);return false;
    }
    if(phase==WAIT){
        if(!read_control()){failed(68,now);return false;}
        if((current&~0x10u)!=0x44){failed(69,now);return false;}
        if(!(current&0x10u))phase=DATA;
        return false;
    }
    if(phase==DATA){
        uint8_t bytes[2];
        if(!ln_s5l8720_i2c_read(0x73,0x41,bytes,2)){failed(70,now);return false;}
        candidate=(uint16_t)((bytes[0]&3u)|((uint16_t)bytes[1]<<2));
        cleanup=0;phase=RESTORE;return false;
    }
    if(phase==RESTORE){
        if(++cleanup>3u){phase=STOP;error=73;valid=false;return false;}
        if(!write_control(saved)){
            if(!error){failures++;streak++;}error=73;valid=false;return false;
        }
        phase=VERIFY;return false;
    }
    if(phase==VERIFY){
        if(!read_control()||current!=saved){
            if(!error){failures++;streak++;}
            error=74;valid=false;phase=cleanup>=3u?STOP:RESTORE;return false;
        }
        owned=false;restores++;due=now+1000000u;phase=streak>=3u?STOP:BASE;
        if(error)return false;
        raw=candidate;mv=(uint16_t)(2500u+((uint32_t)raw*2000u)/1023u);
        sampled=now;samples++;streak=0;valid=true;return true;
    }
    return false;
}
bool ln_n58_battery_close(void){
    valid=false;
    if(!owned){phase=STOP;error=0;return true;}
    if(ln_s5l8720_i2c_active()&&!ln_s5l8720_i2c_recover()){error=72;return false;}
    if(!write_control(saved)||!read_control()||current!=saved){error=75;return false;}
    owned=false;phase=STOP;error=0;restores++;return true;
}
bool ln_n58_battery_reading(uint32_t now,uint16_t *out_raw,uint16_t *out_mv,uint32_t *sample_time){
    if(!out_raw||!out_mv||!sample_time||!valid||now-sampled>=3000000u)return false;
    *out_raw=raw;*out_mv=mv;*sample_time=sampled;return true;
}
void ln_n58_battery_diagnostics(uint32_t out[14]){
    if(!out)return;
    const uint32_t v[]={phase,error,owned,attempts,samples,discarded,raw,mv,saved,current,
        restores,failures,sampled,streak};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
