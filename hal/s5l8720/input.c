/* Native raw wheel + N58 Hold adapter. No Classic GPIO or PMU policy. */
#include "hal/api/input.h"
#include "hal/api/platform.h"
#include "wheel.h"
#include "timer.h"
#include "input.h"
#include "targets/nano4g-n58s/board.h"
#include "targets/nano4g-n58s/motion.h"
#include "targets/nano4g-n58s/rtc_calendar.h"
static struct ln_input_state state;
static struct ln_n58_orientation_state orientation;
static bool ready;
static uint32_t switch_due,reported,last_packets;
static int previous=-1;
static bool motion_started;
static uint32_t motion_due,motion_attempts;
static uint32_t motion_cleanup_attempts,motion_failures,motion_last_error;
static uint32_t hold_errors,last_hold_error,hold_deferred;
static uint32_t jack_due,jack_since;
static bool jack_pending;
static void poll_headphones(uint32_t now){
    if((int32_t)(now-jack_due)<0)return;
    jack_due=now+10000u;
    bool inserted;
    if(!ln_n58_board_headphones(&inserted)){jack_since=now;return;}
    if(inserted!=jack_pending){jack_pending=inserted;jack_since=now;}
    else if(now-jack_since>=30000u)state.headphones=inserted;
}
static void poll_motion(uint32_t now){
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(motion_started&&motion.phase==LN_N58_ACCEL_FAILED){
        motion_last_error=motion.error;motion_failures++;
        motion_started=false;motion_due=now+1000000u;
    }
    if(!motion_started){
        if((motion_attempts||motion_cleanup_attempts)&&(int32_t)(now-motion_due)<0)return;
        /* Failed transactions retain ownership until restoration succeeds.
         * Retry cleanup separately and finitely, never once per UI pass. */
        if(ln_n58_accel_active()||motion.phase==LN_N58_ACCEL_FAILED){
            if(motion_cleanup_attempts>=3u)return;
            motion_cleanup_attempts++;motion_due=now+1000000u;
            if(!ln_n58_accel_close()){
                ln_n58_accel_snapshot(&motion);motion_last_error=motion.error;return;
            }
        }
        if(motion_attempts>=3u)return;
        motion_attempts++;motion_started=ln_n58_accel_init();
        motion_due=ln_s5l8720_time_us()+1000000u;
        if(!motion_started){
            ln_n58_accel_snapshot(&motion);motion_last_error=motion.error;motion_failures++;return;
        }
    }
    /* Keep the status/XYZ/status window within one foreground slice. Each
     * driver call still owns at most one bounded I2C transaction. Stop after
     * five phases or 3 ms of successful work; a bus timeout keeps its own
     * driver deadline and is reported on the next pass. */
    uint32_t started=ln_s5l8720_time_us();
    for(unsigned phase=0;phase<5u;phase++){
        (void)ln_n58_accel_poll(ln_s5l8720_time_us());
        ln_n58_accel_snapshot(&motion);
        if(motion.phase==LN_N58_ACCEL_WAIT||motion.phase==LN_N58_ACCEL_FAILED||
           ln_s5l8720_time_us()-started>=3000u)break;
    }
}
bool ln_input_init(void){
    if(ready)return false;
    state=(struct ln_input_state){0};reported=last_packets=0;previous=-1;
    ln_n58_orientation_init(&orientation);
    motion_started=false;motion_due=motion_attempts=0;
    motion_cleanup_attempts=motion_failures=motion_last_error=0;
    hold_errors=last_hold_error=hold_deferred=0;
    jack_due=jack_since=0;jack_pending=false;
    bool locked;
    if(!ln_n58_board_hold(&locked)||!ln_s5l8720_wheel_init())return false;
    state.hold=locked;
    uint32_t start=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<1000000u;budget++){
        (void)ln_s5l8720_wheel_poll();
        struct ln_s5l8720_wheel_status wheel;ln_s5l8720_wheel_snapshot(&wheel);
        if(wheel.phase==LN_S5L8720_WHEEL_READY){
            /* The handshake includes buttons held before the driver started. */
            state.buttons=locked?0u:wheel.buttons;
            state.timestamp_us=wheel.timestamp_us;
            bool inserted;
            if(ln_n58_board_headphones(&inserted))state.headphones=jack_pending=inserted;
            jack_since=start;jack_due=start+10000u;
            switch_due=start+20000u;ready=true;return true;
        }
        if(wheel.phase==LN_S5L8720_WHEEL_FAILED||ln_s5l8720_time_us()-start>=100000u)break;
    }
    (void)ln_s5l8720_wheel_close();return false;
}
bool ln_input_poll(struct ln_input_state *out){
    if(!ready||!out)return false;
    uint32_t now=ln_s5l8720_time_us();state.wheel_delta=0;
    poll_headphones(now);
    (void)ln_s5l8720_wheel_poll();
    /* The initial LCD wake/frame can exceed the sensor's 100 ms sample lease.
     * Start sampling when the foreground executive actually begins polling. */
    /* The calendar owns I2C until it is quiet. Motion and PMU Hold sampling
     * then resume. The wheel uses a separate controller. */
    bool calendar_owned=ln_n58_rtc_calendar_blocks_reads();
    if(!calendar_owned)poll_motion(now);now=ln_s5l8720_time_us();
    struct ln_s5l8720_wheel_status wheel;ln_s5l8720_wheel_snapshot(&wheel);
    state.packets=wheel.packets;state.invalid_packets=wheel.invalid_packets;
    if(wheel.phase!=LN_S5L8720_WHEEL_READY){state.buttons=state.touched=0;previous=-1;}
    else{
        state.buttons=wheel.buttons;state.touched=wheel.touched;state.wheel_position=wheel.position;
        state.timestamp_us=wheel.timestamp_us;
        if(wheel.packets!=last_packets){
            if(wheel.touched&&previous>=0){
                int delta=(int)wheel.position-previous;
                if(delta>48)delta-=96;else if(delta< -48)delta+=96;
                state.wheel_delta=delta;
            }
            previous=wheel.touched?wheel.position:-1;last_packets=wheel.packets;
        }
    }
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    (void)ln_n58_orientation_sample(&orientation,now,motion.timestamp_us,motion.xyz,
                                    motion_started&&motion.valid&&!motion.error);
    bool sample_pending=motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK;
    if((int32_t)(now-switch_due)>=0&&(sample_pending||calendar_owned))hold_deferred++;
    if((int32_t)(now-switch_due)>=0&&!sample_pending&&!calendar_owned){
        bool locked;
        if(!ln_n58_board_hold(&locked)){
            struct ln_n58_board_state b;ln_n58_board_snapshot(&b);
            hold_errors++;last_hold_error=b.error;
            state.hold=1;state.buttons=state.touched=0;previous=-1;
        }
        else state.hold=locked;
        switch_due=now+20000u;
    }
    if(state.hold){state.buttons=state.touched=0;state.wheel_delta=0;previous=-1;}
    uint32_t sample=state.buttons|((uint32_t)state.touched<<5)|((uint32_t)state.hold<<6)|
        ((uint32_t)state.headphones<<7);
    bool changed=sample!=reported||state.wheel_delta;
    reported=sample;*out=state;return changed;
}
void ln_input_snapshot(struct ln_input_state *out){if(out)*out=state;}
void ln_n58_input_orientation_snapshot(struct ln_n58_orientation_state *out){if(out)*out=orientation;}
void ln_n58_input_rotation_lock(bool locked){ln_n58_orientation_lock(&orientation,locked);}
#if !defined(LINNET_PROFILE_RELEASE) || defined(LINNET_N58_BRINGUP)
void ln_input_diagnostics(uint32_t words[16]){
    for(unsigned n=0;n<16;n++)words[n]=0;
    struct ln_s5l8720_wheel_status wheel;ln_s5l8720_wheel_snapshot(&wheel);
    words[0]=ready;words[1]=wheel.last_packet;words[2]=wheel.last_events;words[3]=wheel.handshakes;
    words[4]=wheel.phase;words[5]=wheel.error;
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    /* A9: attempt/cleanup counts in low bytes, failure count in high half;
     * current error low half, last recovered error high half. */
    words[6]=motion_attempts|(motion_cleanup_attempts<<8)|(motion_failures<<16);
    words[7]=motion.phase|(motion.service_stalls<<8);words[8]=motion.error|(motion_last_error<<16);
    struct ln_n58_board_state b;ln_n58_board_snapshot(&b);
    words[9]=hold_errors;words[10]=last_hold_error;words[11]=b.hold_before;
    words[12]=b.hold_after;words[13]=b.hold_valid;words[14]=b.hold_locked;words[15]=hold_deferred;
}
#endif
