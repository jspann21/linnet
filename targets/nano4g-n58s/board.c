/* Native N58 board controls, reusing the owned I2C driver. Wiring and the LED
 * tuple come from native Hold/backlight qualification. Level 128/control 3
 * was visually confirmed. The brightness control uses levels 64 through 128. */
#include "board.h"
#include "hal/s5l8720/i2c.h"
#include "hal/arm1176/state.h"
static struct ln_n58_board_state state;
static bool read_led(uint8_t values[2]){return ln_s5l8720_i2c_read(0x73,0x30,values,2);}
static bool write_led(uint8_t reg,uint8_t value){return ln_s5l8720_i2c_write(0x73,reg,&value,1);}
bool ln_n58_board_headphones(bool *inserted){
    if(!inserted)return false;
    volatile const uint32_t *jack=(volatile const uint32_t *)(uintptr_t)0x3cf000a4u;
    uint32_t before=*jack;ln_arm1176_barrier();uint32_t after=*jack;
    if((before^after)&1u)return false;
    *inserted=(after&1u)!=0;return true;
}
bool ln_n58_board_hold(bool *locked){
    if(!locked)return false;
    state.hold_valid=0;
    if(!ln_s5l8720_i2c_read(0x73,5,&state.hold_before,1)||
       !ln_s5l8720_i2c_read(0x73,5,&state.hold_after,1)){state.error=64;return false;}
    if((state.hold_before^state.hold_after)&1u){state.error=65;return false;}
    state.hold_locked=!(state.hold_before&1u);state.hold_valid=1;
    state.error=0;*locked=state.hold_locked;return true;
}
bool ln_n58_board_light_active(void){return state.light_owned;}
bool ln_n58_board_light_restore(void){
    if(!state.light_owned)return true;
    if(ln_s5l8720_i2c_active()&&!ln_s5l8720_i2c_recover()){state.error=69;return false;}
    bool control=write_led(0x31,state.saved_led[1]);
    bool level=write_led(0x30,state.saved_led[0]);
    bool read=read_led(state.current_led);
    if(!control||!level||!read||state.current_led[0]!=state.saved_led[0]||
       state.current_led[1]!=state.saved_led[1]){state.error=70;return false;}
    state.light_owned=0;state.error=0;return true;
}
bool ln_n58_board_light_open(void){
    if(state.light_owned)return false;
    return ln_n58_board_light_set(true);
}
bool ln_n58_board_light_set(bool on){
    return ln_n58_board_backlight(on,128);
}
bool ln_n58_board_backlight(bool on,uint8_t level){
    if(level<64||level>128||ln_s5l8720_i2c_active())return false;
    if(!state.light_owned){
        if(!read_led(state.saved_led)){state.error=66;return false;}
        if(state.saved_led[1]&~3u){state.error=67;return false;}
        state.light_owned=1;
    }
    uint8_t control=on?3:0;
    if((on&&!write_led(0x30,level))||!write_led(0x31,control)||!read_led(state.current_led)||
       (on&&state.current_led[0]!=level)||state.current_led[1]!=control){
        state.error=68;if(ln_n58_board_light_restore())state.error=68;return false;
    }
    state.error=0;return true;
}
void ln_n58_board_snapshot(struct ln_n58_board_state *out){if(out)*out=state;}
