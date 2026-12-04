/* N58 power, calendar and backlight through the board's I2C owner. */
#include "hal/api/power.h"
#include "i2c.h"
#include "timer.h"
#include "targets/nano4g-n58s/board.h"
#include "targets/nano4g-n58s/motion.h"
#include "targets/nano4g-n58s/rtc.h"
#include "targets/nano4g-n58s/rtc_calendar.h"
#include "targets/nano4g-n58s/pmu.h"
#include "targets/nano4g-n58s/battery.h"
static struct ln_power_state state;
static bool light_pending,light_requested;
static uint8_t light_brightness;
enum { PMU=0x73, STATUS_A=0x04, SYSTEM_CONTROL=0x0a, LED_CONTROL=0x31, INPUT_LIMIT=0x33 };
static bool read_sources(void){
    uint8_t status[3],flags=0;
    if(!ln_s5l8720_i2c_read(PMU,STATUS_A,status,sizeof(status)))return false;
    if(status[0]&8u)flags|=LINNET_POWER_USB;
    if(status[2]&8u)flags|=LINNET_POWER_FIREWIRE;
    if(flags&&(status[1]&6u))flags|=LINNET_POWER_CHARGING;
    state.flags=(state.flags&LINNET_POWER_BATTERY_VALID)|flags;
    return true;
}
static void apply_backlight(bool on,uint8_t brightness){
    uint8_t level=64u+((uint32_t)brightness*64u+127u)/255u;
    bool ok=ln_n58_board_backlight(on,level);
    if(ok){state.backlight_on=on;state.brightness=on?brightness:0;}
    else{state.flags|=LINNET_POWER_I2C_FAULT;state.failures++;}
}
bool ln_power_i2c_read(uint8_t address,uint8_t reg,uint8_t *out,uint32_t size){
    return !ln_n58_rtc_calendar_blocks_reads()&&ln_s5l8720_i2c_read(address,reg,out,size);
}
bool ln_power_i2c_write(uint8_t address,uint8_t reg,uint8_t value){
    (void)address;(void)reg;(void)value;return false;
}
bool ln_power_init(void){
    if(ln_n58_rtc_calendar_blocks_reads())return false;
    if(!ln_s5l8720_time_init())return false;
    state=(struct ln_power_state){0};
    light_pending=false;
    ln_n58_rtc_init(ln_s5l8720_time_us());
    ln_n58_rtc_calendar_init();
    ln_n58_pmu_init(ln_s5l8720_time_us());
    ln_n58_battery_init(ln_s5l8720_time_us());
    if(!read_sources())return false;
    uint8_t limit;
    if(ln_s5l8720_i2c_read(PMU,INPUT_LIMIT,&limit,1)){
        if((limit&3u)==0)state.charge_limit_ma=100;
        if((limit&3u)==2)state.charge_limit_ma=500;
    }
    state.next_sample_us=ln_s5l8720_time_us()+200000u;
    return true;
}
bool ln_power_poll(uint32_t now,struct ln_power_state *out){
    if(!out)return false;
    if(ln_n58_rtc_calendar_blocks_reads()){*out=state;return false;}
    bool changed=false;
    if(light_pending){
        light_pending=false;apply_backlight(light_requested,light_brightness);changed=true;
    }
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK){*out=state;return false;}
    if((int32_t)(now-state.next_sample_us)>=0){
        uint8_t old=state.flags;state.next_sample_us=now+200000u;
        if(!read_sources()){state.flags|=LINNET_POWER_I2C_FAULT;state.failures++;}
        changed|=old!=state.flags;
    }else if((int32_t)(now-ln_n58_rtc_deadline())>=0)changed=ln_n58_rtc_poll(now);
    else if(ln_n58_pmu_discovery_pending())(void)ln_n58_pmu_discover(now);
    else (void)ln_n58_battery_poll(now);
    uint16_t raw,mv;uint32_t sampled;
    if(ln_n58_battery_reading(now,&raw,&mv,&sampled)){
        if(!(state.flags&LINNET_POWER_BATTERY_VALID)||sampled!=state.sampled_us){
            state.samples++;state.sampled_us=sampled;state.battery_raw=raw;state.battery_mv=mv;
            /* Approximate charge from the usable cell-voltage interval. */
            state.battery_percent=mv<=3450u?0:mv>=4200u?100:(uint8_t)((mv-3450u)*100u/750u);
            state.flags|=LINNET_POWER_BATTERY_VALID;changed=true;
        }
    }else if(state.flags&LINNET_POWER_BATTERY_VALID){
        state.flags&=(uint8_t)~LINNET_POWER_BATTERY_VALID;changed=true;
    }
    *out=state;return changed;
}
void ln_power_snapshot(struct ln_power_state *out){if(out)*out=state;}
uint32_t ln_power_next_deadline(void){
    if(ln_n58_rtc_calendar_busy())return ln_n58_rtc_calendar_deadline();
    if(ln_n58_rtc_calendar_blocks_reads())return ln_s5l8720_time_us()+1000000u;
    uint32_t rtc=ln_n58_rtc_deadline();
    uint32_t due=(int32_t)(rtc-state.next_sample_us)<0?rtc:state.next_sample_us;
    uint32_t pmu=ln_n58_pmu_deadline();
    if(ln_n58_pmu_discovery_pending()&&(int32_t)(pmu-due)<0)due=pmu;
    if(!ln_n58_pmu_discovery_pending()&&ln_n58_battery_pending()){
        uint32_t battery=ln_n58_battery_deadline();if((int32_t)(battery-due)<0)due=battery;
    }
    return due;
}
uint8_t ln_power_sources(void){return state.flags&(LINNET_POWER_USB|LINNET_POWER_FIREWIRE);}
void ln_power_backlight(bool on,uint8_t brightness){
    if(ln_n58_rtc_calendar_blocks_reads()){
        light_pending=true;light_requested=on;light_brightness=brightness;return;
    }
    light_pending=false;apply_backlight(on,brightness);
}
bool ln_power_sleep(void){
    if(ln_n58_rtc_calendar_blocks_reads()||!ln_n58_board_light_set(false))return false;
    light_pending=false;state.backlight_on=false;state.sleeping=true;return true;
}
bool ln_power_wake(void){state.sleeping=false;return true;}
bool ln_power_shutdown(uint8_t sources){
    (void)sources; /* The N58 retains its board wake configuration. */
    if(!ln_n58_rtc_calendar_close()||!ln_n58_battery_close())return false;
    uint8_t led=2,observed,standby=1;
    return ln_s5l8720_i2c_write(PMU,LED_CONTROL,&led,1)&&
        ln_s5l8720_i2c_read(PMU,LED_CONTROL,&observed,1)&&observed==led&&
        ln_s5l8720_i2c_write(PMU,SYSTEM_CONTROL,&standby,1);
}
bool ln_power_charge_limit(uint16_t milliamps){
    if((milliamps!=100&&milliamps!=500)||ln_n58_rtc_calendar_blocks_reads())return false;
    uint8_t saved,desired,readback;
    if(!ln_s5l8720_i2c_read(PMU,INPUT_LIMIT,&saved,1))return false;
    desired=(uint8_t)((saved&~3u)|(milliamps==500?2u:0u));
    if(saved!=desired){
        if(milliamps==100){
            uint16_t raw,mv;uint32_t sampled;
            if(!ln_n58_battery_reading(ln_s5l8720_time_us(),&raw,&mv,&sampled)||mv<3450u)return false;
        }
        if(!ln_s5l8720_i2c_write(PMU,INPUT_LIMIT,&desired,1)||
           !ln_s5l8720_i2c_read(PMU,INPUT_LIMIT,&readback,1)||readback!=desired)return false;
    }
    state.charge_limit_ma=milliamps;return true;
}
void ln_power_clock_snapshot(struct ln_clock_state *out){
    if(!out)return;struct ln_calendar c;
    bool valid=ln_n58_rtc_snapshot(ln_s5l8720_time_us(),&c)==LN_CALENDAR_READ_VALID;
    *out=valid?(struct ln_clock_state){c.hour,c.minute,c.second,true}:(struct ln_clock_state){.valid=false};
}
enum ln_calendar_read_result ln_power_calendar_read_status(struct ln_calendar *out){
    return ln_n58_rtc_snapshot(ln_s5l8720_time_us(),out);
}
bool ln_power_calendar_read(struct ln_calendar *out){return ln_power_calendar_read_status(out)==LN_CALENDAR_READ_VALID;}
enum ln_calendar_result ln_power_calendar_set(const struct ln_calendar *value){
#ifdef LINNET_N58_RTC_WRITE_CANDIDATE
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(ln_n58_battery_busy()||ln_n58_pmu_discovery_pending()||
       (motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK))return LN_CALENDAR_UNAVAILABLE;
    return ln_n58_rtc_calendar_begin(value,ln_s5l8720_time_us());
#else
    (void)value;return LN_CALENDAR_UNAVAILABLE;
#endif
}
bool ln_power_calendar_busy(void){return ln_n58_rtc_calendar_busy();}
enum ln_calendar_result ln_power_calendar_poll(void){return ln_n58_rtc_calendar_step(ln_s5l8720_time_us());}
