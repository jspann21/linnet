/* Read-only board admission through the native I2C0 engine. Device policy
 * excludes PMU event reads, sensor filter-reset, arbitrary slaves and writes. */
#include "hal/s5l8720/i2c.h"
#include "boot/include/linnet_bytes.h"
#ifdef LINNET_N58_NATIVE_BOARD
#include "targets/nano4g-n58s/board.h"
static uint32_t board_status;
void ln_n58_native_board_probe(unsigned action,uint8_t out[64]){
    if(action==1)board_status=ln_n58_board_light_open()?1:64;
    if(action==2)board_status=ln_n58_board_light_restore()?1:65;
    if(action==3){bool hold;board_status=ln_n58_board_hold(&hold)?1:66;}
    struct ln_n58_board_state s;ln_n58_board_snapshot(&s);
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','B','R','D','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    ln_write_le32(out+8,board_status);ln_write_le32(out+12,s.error);
    ln_write_le32(out+16,s.light_owned);ln_write_le32(out+20,s.hold_valid);
    ln_write_le32(out+24,s.hold_locked);
    out[28]=s.saved_led[0];out[29]=s.saved_led[1];
    out[32]=s.current_led[0];out[33]=s.current_led[1];
    out[36]=s.hold_before;out[40]=s.hold_after;
}
#endif
#ifdef LINNET_N58_NATIVE_MOTION
#include "targets/nano4g-n58s/motion.h"
#include "hal/s5l8720/timer.h"
static uint32_t motion_status;
void ln_n58_native_motion_poll(void){
    (void)ln_n58_accel_poll(ln_s5l8720_time_us());
}
void ln_n58_native_motion_probe(unsigned action,uint8_t out[64]){
    if(action==1)motion_status=ln_n58_accel_init()?1:64;
    if(action==2)motion_status=ln_n58_accel_close()?1:65;
    struct ln_n58_accel_state s;ln_n58_accel_snapshot(&s);
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','M','O','T','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    const uint32_t words[]={motion_status,s.phase,s.error,s.samples,s.discarded,
        s.timestamp_us,s.span_us,s.next_deadline,s.address,s.saved_control};
    for(unsigned n=0;n<10;n++)ln_write_le32(out+8+4*n,words[n]);
    for(unsigned n=0;n<3;n++)out[48+n]=(uint8_t)s.xyz[n];
    out[51]=s.valid;out[52]=s.status_before;out[53]=s.status_after;
    ln_write_le32(out+56,ln_n58_accel_active());
}
#endif
void ln_n58_native_i2c_probe(unsigned value,unsigned index,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','I','I','C','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    bool ok=false;
    if(value==0xffffu&&!index)ok=true;
    else if(value==0xfffeu&&index==0x4c4e)ok=ln_s5l8720_i2c_recover();
    else{
        unsigned slave=index&255u,bytes=index>>8;
        if(value>255u||!bytes||bytes>16u)goto done;
        bool allowed=(slave==0x73&&value>=4u&&value+bytes<=0x40u)||
            ((slave==0x1c||slave==0x1d)&&bytes==1&&
             (value==0x0f||(value>=0x20&&value<=0x22)||value==0x27||
              value==0x29||value==0x2b||value==0x2d));
        if(allowed)ok=ln_s5l8720_i2c_read((uint8_t)slave,(uint8_t)value,out+32,bytes);
    }
done:;
    struct ln_s5l8720_i2c_status state;ln_s5l8720_i2c_snapshot(&state);
    ln_write_le32(out+8,ok?1:64);ln_write_le32(out+12,state.phase);
    ln_write_le32(out+16,state.error);ln_write_le32(out+20,state.completed);
    ln_write_le32(out+24,state.elapsed_us);ln_write_le32(out+28,state.restore_mask);
    ln_write_le32(out+48,ln_s5l8720_i2c_active());ln_write_le32(out+52,state.hardware_status);
    ln_write_le32(out+56,state.transactions);ln_write_le32(out+60,state.failures);
}
