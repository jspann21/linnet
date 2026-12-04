/* Linnet native LIS302DL lifecycle. Register facts: ST LIS302DL Rev 4,
 * https://www.st.com/resource/en/datasheet/lis302dl.pdf sections 5.1 and 7.
 * The local motion diagnostic qualified normal 100 Hz +/-2g XYZ and exact
 * CTRL1 restoration. Filters, interrupts, self-test and trim stay untouched. */
#include "motion.h"
#include "hal/s5l8720/i2c.h"
#include "hal/s5l8720/timer.h"
static struct ln_n58_accel_state state;
static bool active;
static uint32_t sample_started,expiry,last_service,last_stall_gap;
static int8_t candidate[3];
static bool read_reg(uint8_t reg,uint8_t *out){return ln_s5l8720_i2c_read(state.address,reg,out,1);}
static bool fail(uint32_t error){state.error=error;state.phase=LN_N58_ACCEL_FAILED;state.valid=0;return false;}
bool ln_n58_accel_active(void){return active;}
bool ln_n58_accel_close(void){
    state.valid=0;
    if(ln_s5l8720_i2c_active()&&!ln_s5l8720_i2c_recover())return fail(70);
    if(!active){state.phase=LN_N58_ACCEL_OFF;return true;}
    uint8_t restored;
    if(!ln_s5l8720_i2c_write(state.address,0x20,&state.saved_control,1)||
       !read_reg(0x20,&restored)||restored!=state.saved_control)return fail(71);
    active=false;state.error=0;state.phase=LN_N58_ACCEL_OFF;return true;
}
bool ln_n58_accel_init(void){
    if(active||ln_s5l8720_i2c_active())return false;
    if(!ln_s5l8720_time_init())return fail(74);
    state=(struct ln_n58_accel_state){0};
    unsigned found=0;
    for(unsigned address=0x1c;address<=0x1d;address++){
        uint8_t identity;
        if(ln_s5l8720_i2c_read((uint8_t)address,0x0f,&identity,1)&&identity==0x3b){
            state.address=(uint8_t)address;found++;
        }
        if(ln_s5l8720_i2c_active())return fail(64);
    }
    if(found!=1)return fail(65);
    uint8_t identity,filter,interrupt;
    if(!read_reg(0x0f,&identity)||identity!=0x3b||!read_reg(0x20,&state.saved_control)||
       !read_reg(0x21,&filter)||!read_reg(0x22,&interrupt))return fail(66);
    if((state.saved_control!=7&&state.saved_control!=0x47)||filter||interrupt)return fail(67);
    active=true;
    uint8_t control=0x47;
    if(!ln_s5l8720_i2c_write(state.address,0x20,&control,1)||
       !read_reg(0x20,&control)||control!=0x47){
        fail(68);if(ln_n58_accel_close())state.error=68;return false;
    }
    uint32_t now=ln_s5l8720_time_us();
    last_stall_gap=0;
    state.phase=LN_N58_ACCEL_WAIT;state.next_deadline=now;expiry=now+100000u;last_service=now;return true;
}
bool ln_n58_accel_poll(uint32_t now){
    if(!active||state.phase==LN_N58_ACCEL_FAILED)return false;
    uint32_t gap=now-last_service;last_service=now;
    /* Foreground starvation is not a sensor timeout. Drop every partial or
     * stale observation after a missed service lease and read fresh status.
     * Two missed 100 Hz periods already invalidate an in-flight XYZ read.
     * Continuous polling without data-ready still expires below. */
    if(gap>=20000u){
        state.valid=0;state.discarded++;state.service_stalls++;
        last_stall_gap=gap;
        state.phase=LN_N58_ACCEL_WAIT;state.next_deadline=now;expiry=now+100000u;
    }
    if((int32_t)(now-state.next_deadline)<0)return false;
    uint8_t raw;
    if(state.phase==LN_N58_ACCEL_WAIT){
        if(!read_reg(0x27,&raw))return fail(72);
        state.status_before=raw;
        if(!(raw&8u)){
            if((int32_t)(now-expiry)>=0)return fail(69);
            state.next_deadline=now+1000u;return false;
        }
        /* A fresh conversion near the end of the WAIT lease must receive a
         * complete read window, not inherit an almost-expired waiting lease.
         * The final status/span check still refuses incoherent samples. */
        sample_started=now;expiry=now+100000u;state.phase=LN_N58_ACCEL_X;
    }else if(state.phase>=LN_N58_ACCEL_X&&state.phase<=LN_N58_ACCEL_Z){
        unsigned axis=state.phase-LN_N58_ACCEL_X;
        if(!read_reg((uint8_t)(0x29+2u*axis),&raw))return fail(72);
        candidate[axis]=(int8_t)raw;state.phase++;
    }else if(state.phase==LN_N58_ACCEL_CHECK){
        if(!read_reg(0x27,&raw))return fail(72);
        uint32_t ended=ln_s5l8720_time_us();
        state.status_after=raw;state.span_us=ended-sample_started;
        state.phase=LN_N58_ACCEL_WAIT;state.next_deadline=sample_started+10000u;
        /* Reject a read crossing another data-ready/overrun observation or a
         * long executive stall. Keep both status bytes and read span: these
         * are raw observations, not a claim of a hardware-atomic XYZ latch. */
        if(raw||state.span_us>=9000u){
            state.discarded++;state.next_deadline=ended+1000u;return false;
        }
        for(unsigned n=0;n<3;n++)state.xyz[n]=candidate[n];
        state.samples++;state.timestamp_us=ended;state.valid=1;state.error=0;
        expiry=ended+100000u;return true;
    }else return fail(73);
    state.next_deadline=ln_s5l8720_time_us();return false;
}
void ln_n58_accel_snapshot(struct ln_n58_accel_state *out){if(out)*out=state;}
void ln_n58_accel_diagnostics(uint32_t out[14]){
    if(!out)return;
    const uint32_t v[]={state.phase,state.error,state.samples,state.discarded,
        state.status_before,state.status_after,state.span_us,sample_started,expiry,
        last_service,last_stall_gap,state.service_stalls,active,ln_s5l8720_time_us()};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
