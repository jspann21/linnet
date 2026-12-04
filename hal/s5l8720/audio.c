/* N58 audio candidate. Hardware facts and Apple 1.0.4 corroboration are in
 * targets/nano4g-n58s/audio.md. This adapter uses Linnet's existing playback
 * engine; no third-party codec/PCM implementation is imported. */
#include "hal/api/audio.h"
#include "hal/api/click_pcm.h"
#include "hal/api/core.h"
#include "hal/api/display.h"
#include "hal/codecs/codec.h"
#include "hal/arm1176/state.h"
#include "services/audio/dsp.h"
#include "services/music/library.h"
#include "services/music/player.h"
#include "i2c.h"
#include "irq.h"
#include "timer.h"
#include "pcm_dma.h"
#include "memory_layout.h"
#include "audio_control.h"
#include "targets/nano4g-n58s/board.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define AUDIO_MEMORY __attribute__((section(".dram.audio"),aligned(32)))
static bool board_owned,codec_admitted,i2s_owned,codec_muted=true,dock_enabled;
/* N58 routing candidates from the published board mux and Apple bootloader's
 * public GPIO table (body0x10200). Signal roles remain unqualified. Preserve
 * GPIO2.7 (I2C), GPIO0.4..5 (UART), outputs and every other field. */
#define SERIAL_PIN_MASK 0x0fff0000u
#define SERIAL_PIN_MODE 0x02230000u
#define SERIAL_PIN0_MASK 0xff000000u
#define SERIAL_PIN0_MODE 0x32000000u
static uint32_t serial_pins,serial_pins0;
static bool serial_pins_owned;
static uint32_t reset_snapshot[14];
static uint32_t initial_codec[14],initial_clocks[14];
static void capture_initial(void);
void ln_n58_audio_initial_diagnostics(unsigned selector,uint32_t out[14]){
    for(unsigned n=0;n<14;n++)out[n]=selector?initial_clocks[n]:initial_codec[n];
}
void ln_n58_audio_reset_diagnostics(uint32_t out[14]){
    for(unsigned n=0;n<14;n++)out[n]=reset_snapshot[n];
}
static uint8_t output_gain;
static uint32_t feedback_rate=44100u;
static volatile uint32_t software_gain=65536u;
static uint32_t scaled[1024] AUDIO_MEMORY;
static bool codec_read(uint8_t reg,uint8_t *value){return ln_s5l8720_i2c_read(0x4a,reg,value,1);}
static bool stream_codec_write(uint8_t reg,uint16_t value){
    uint8_t byte=(uint8_t)value;
    return value<=255u&&ln_s5l8720_i2c_write(0x4a,reg,&byte,1);
}
static bool change(uint8_t reg,uint8_t mask,uint8_t bits){
    uint8_t before,after;
    return codec_read(reg,&before)&&stream_codec_write(reg,(before&~mask)|(bits&mask))&&
        codec_read(reg,&after)&&(after&mask)==(bits&mask);
}
static uint8_t speed(uint32_t rate){
    switch(rate){
    case 8000:return 0x1d;case 11025:return 0x1b;case 12000:return 0x19;
    case 16000:return 0x15;case 22050:return 0x13;case 24000:return 0x11;
    case 32000:return 0x0d;case 44100:return 0x0b;case 48000:return 9;
    default:return 0;
    }
}
bool ln_codec_rate_supported(uint32_t rate){return speed(rate)!=0;}
bool ln_codec_rate(ln_codec_writer write,uint32_t rate){
    return write==stream_codec_write&&speed(rate)&&change(5,0x1f,speed(rate));
}
static bool outputs(bool mute){
    bool ok=true;
    for(unsigned n=0;n<4;n++){
        uint8_t gain=n<2?output_gain:0;
        if(mute||(n>=2&&!dock_enabled))gain|=0x80;
        if(!stream_codec_write((uint8_t)(0x1a+n),gain))ok=false;
    }
    return ok;
}
bool ln_codec_volume(ln_codec_writer write,int32_t db){
    if(write!=stream_codec_write||db<-1020||db>0)return false;
    int32_t analog=db<-600?-60:(db-9)/10;
    uint8_t old=output_gain;output_gain=(uint8_t)analog&0x7f;
    if(!outputs(codec_muted)){output_gain=old;return false;}
    software_gain=db<-600?ln_dsp_gain_from_db((db+600)*65536/10):65536u;
    return true;
}
bool ln_codec_lineout(ln_codec_writer write,bool enabled){
    if(write!=stream_codec_write||!change(3,0x0f,enabled?0x0a:0x0f))return false;
    dock_enabled=enabled;return outputs(codec_muted);
}
bool ln_codec_digital_mute(ln_codec_writer write,bool mute){
    return write==stream_codec_write&&change(7,0x10,mute?0x10:0);
}
bool ln_codec_analog_mute(ln_codec_writer write,bool mute){
    if(write!=stream_codec_write)return false;
    /* Failed or partial opening remains conservatively owned as open. */
    codec_muted=mute;return outputs(mute);
}
bool ln_codec_mute(ln_codec_writer write,bool mute){
    if(mute){bool digital=ln_codec_digital_mute(write,true);
        bool analog=ln_codec_analog_mute(write,true);return digital&&analog;}
    return ln_codec_analog_mute(write,false)&&ln_codec_digital_mute(write,false);
}
bool ln_codec_init(ln_codec_writer write,uint32_t rate){
    if(write!=stream_codec_write||!speed(rate)||!board_owned||!codec_admitted)return false;
    codec_muted=true;dock_enabled=false;output_gain=0x44;software_gain=65536u;
    /* Apple 1.0.4 cold power-up leaves register7 bit4 clear before enabling
     * the serial clock in register5. Its resume-only bit4 sequence does not
     * establish that bit as a streaming mute. Keep the analog outputs muted
     * while the shared stream owner primes zeros. */
    bool ok=change(2,1,1)&&ln_codec_rate(write,rate)&&write(3,0xaf)&&
        change(4,0x2e,0x20)&&change(7,0x1c,0x0c)&&change(0x0f,0x80,0x80)&&
        outputs(true)&&change(2,1,0)&&ln_core_delay_us(75000)&&change(5,0xc0,0xc0)&&
        change(2,0xce,0xce)&&write(0x0b,0x3d)&&write(0x0c,0x3d)&&change(8,0x0f,0)&&
        change(0x10,0x80,0x80)&&change(0x11,0x80,0x80);
    if(ok)capture_initial();return ok;
}
static bool stream_shutdown(uint32_t settling){
    if(!codec_admitted)return true;
    if(!ln_codec_mute(stream_codec_write,true))return false;
    while(settling){uint32_t slice=settling>100000u?100000u:settling;
        if(!ln_core_delay_us(slice))return false;settling-=slice;}
    return change(2,1,1)&&change(4,1,1)&&ln_core_delay_us(1000);
}
bool ln_codec_off(ln_codec_writer write){return write==stream_codec_write&&stream_shutdown(193000u);}
static bool audio_irq(void *context){(void)context;ln_audio_irq();return true;}
static bool stream_power(bool reset){
    if(!ln_arm1176_runtime_ready())return false;
    if(reset){
        uint32_t pins=REG(0x3cf00080u),mode=(pins>>24)&15u;
        if(mode!=0u&&mode!=1u&&mode!=14u&&mode!=15u)return false;
        uint32_t serial=REG(0x3cf00040u);
        for(unsigned shift=16;shift<=24;shift+=4){
            uint32_t function=(serial>>shift)&15u;
            if(function&&function!=((SERIAL_PIN_MODE>>shift)&15u))return false;
        }
        uint32_t serial0=REG(0x3cf00000u);
        for(unsigned shift=24;shift<=28;shift+=4){
            uint32_t function=(serial0>>shift)&15u;
            if(function&&function!=((SERIAL_PIN0_MODE>>shift)&15u))return false;
        }
        for(unsigned n=0;n<14;n++)reset_snapshot[n]=0;
        reset_snapshot[1]=pins;reset_snapshot[2]=REG(0x3cf00084u);
        uint8_t rail,control;
        if(!ln_s5l8720_i2c_read(0x73,0x21,&rail,1)||
           !ln_s5l8720_i2c_read(0x73,0x11,&control,1))return false;
        /* D1759 codec LDO. Leave it on when stopped, as retail firmware does. */
        uint8_t voltage=6,enabled=control|4u;
        if((rail!=6&&!ln_s5l8720_i2c_write(0x73,0x21,&voltage,1))||
           (!(control&4)&&!ln_s5l8720_i2c_write(0x73,0x11,&enabled,1))||
           !ln_core_delay_us(1000))return false;
        if(!ln_s5l8720_irq_register(16,audio_irq,0))return false;
        board_owned=true;codec_admitted=false;
        /* Mode1 preserves PDAT. The E/F aliases drive low/high when selected;
         * selecting F after clearing PDAT would cancel reset immediately.
         * Preserve every neighboring LCD/control field. */
        REG(0x3c50000cu)=(REG(0x3c50000cu)&0xffff8000u)|0x8003u;
        REG(0x3cf00084u)&=~(1u<<6);
        REG(0x3cf00080u)=(pins&~0x0f000000u)|0x01000000u;
        ln_arm1176_barrier();
        reset_snapshot[3]=REG(0x3cf00080u);reset_snapshot[4]=REG(0x3cf00084u);reset_snapshot[0]=1;
        if(((reset_snapshot[3]>>24)&15u)!=1u||(reset_snapshot[4]&(1u<<6))||!ln_core_delay_us(100))return false;
        serial_pins=serial&SERIAL_PIN_MASK;serial_pins0=serial0&SERIAL_PIN0_MASK;serial_pins_owned=true;
        reset_snapshot[8]=serial;
        REG(0x3cf00040u)=(REG(0x3cf00040u)&~SERIAL_PIN_MASK)|SERIAL_PIN_MODE;
        REG(0x3cf00000u)=(REG(0x3cf00000u)&~SERIAL_PIN0_MASK)|SERIAL_PIN0_MODE;
        ln_arm1176_barrier();reset_snapshot[9]=REG(0x3cf00040u);
        if((reset_snapshot[9]&SERIAL_PIN_MASK)!=SERIAL_PIN_MODE)return false;
        reset_snapshot[11]=serial0;reset_snapshot[12]=REG(0x3cf00000u);
        if((reset_snapshot[12]&SERIAL_PIN0_MASK)!=SERIAL_PIN0_MODE)return false;
        REG(0x3c50000cu)&=~0x8000u;
    }else{
        if(!board_owned)return false;
        reset_snapshot[5]=REG(0x3cf00084u);
        if(reset_snapshot[5]&(1u<<6))return false;
        REG(0x3cf00084u)|=1u<<6;
        ln_arm1176_barrier();reset_snapshot[6]=REG(0x3cf00084u);
        if(!(reset_snapshot[6]&(1u<<6)))return false;
        uint8_t id,again;
        if(!ln_core_delay_us(2000)||!codec_read(1,&id)||!codec_read(1,&again)||
           id!=again||id!=0x69)return false;
        /* 0x69 is the admitted board revision, not a universal part ID. */
        codec_admitted=true;reset_snapshot[0]=2;reset_snapshot[7]=id;
    }
    ln_arm1176_barrier();return true;
}
static bool stream_clock(uint32_t rate,uint32_t *codec_rate){
    if(!board_owned||!codec_rate||!speed(rate)||!ln_n58_pcm_idle())return false;
    /* OSC0/4 only. CPU, SDRAM PLLs/dividers and all other peripheral bits
     * retain their admitted values. Codec supplies I2S BCLK/LRCK. */
    REG(0x3c50000cu)|=0x8000u;
    REG(0x3c50000cu)=(REG(0x3c50000cu)&0xffff8000u)|3u;
    if(!ln_core_delay_us(100))return false;
    REG(0x3c50000cu)&=~0x8000u;
    REG(0x3c50004cu)&=~(1u<<7);
    i2s_owned=true;
    REG(0x3ca00008u)=0;REG(0x3ca00000u)=1;
    REG(0x3ca00004u)=0x03100081u;REG(0x3ca00040u)=6000000u/rate;
    REG(0x3ca00030u)=0x1000u;
    ln_arm1176_barrier();*codec_rate=rate;return true;
}
static bool stream_clock_off(void){
    if(!ln_n58_pcm_release())return false;
    if(!board_owned)return true;
    if(i2s_owned){
        REG(0x3ca00008u)=0;REG(0x3ca00034u)=0;REG(0x3ca00000u)=0;
        uint32_t began=ln_s5l8720_time_us();unsigned budget=1000000;
        while(!(REG(0x3ca00000u)&2u))
            if(!budget--||ln_s5l8720_time_us()-began>=20000u)return false;
    }
    REG(0x3cf00084u)&=~(1u<<6);REG(0x3c50000cu)|=0x8000u;
    if(i2s_owned)REG(0x3c50004cu)|=1u<<7;
    if(serial_pins_owned){
        REG(0x3cf00040u)=(REG(0x3cf00040u)&~SERIAL_PIN_MASK)|serial_pins;
        REG(0x3cf00000u)=(REG(0x3cf00000u)&~SERIAL_PIN0_MASK)|serial_pins0;
        ln_arm1176_barrier();reset_snapshot[10]=REG(0x3cf00040u);
        if((reset_snapshot[10]&SERIAL_PIN_MASK)!=serial_pins)return false;
        reset_snapshot[13]=REG(0x3cf00000u);
        if((reset_snapshot[13]&SERIAL_PIN0_MASK)!=serial_pins0)return false;
        serial_pins_owned=false;
    }
    ln_arm1176_barrier();board_owned=codec_admitted=i2s_owned=false;return true;
}
static void stream_publish(const void *p,uint32_t bytes){(void)p;(void)bytes;ln_arm1176_barrier();}
static const int16_t *stream_scale(const int16_t *samples,uint32_t frames){
    int32_t gain=(int32_t)software_gain;
    if(gain==65536u)return samples;
    for(uint32_t n=0;n<frames;n++){
        int32_t left=(int32_t)samples[n*2]*gain/65536;
        int32_t right=(int32_t)samples[n*2+1]*gain/65536;
        scaled[n]=(uint16_t)left|((uint32_t)(uint16_t)right<<16);
    }
    return (const int16_t *)scaled;
}
static bool stream_display_wait(uint32_t due){
    /* Low-rate zero priming can span several panel deadlines. Advance only
     * an already submitted immutable frame; never re-enter USB, input, media
     * or codec control from inside a stream transition. IRQs remain live. */
    if(ln_display_busy()&&!ln_display_service(LINNET_DISPLAY_SERVICE_PAIRS))return false;
    ln_core_idle_until(due);return true;
}
#define STREAM_CLOCK_GATING 1
#define STREAM_CLICK_RATE feedback_rate
#define stream_wait_until stream_display_wait
#define stream_irq_enable(enabled) ln_s5l8720_irq_enable(16,enabled)
#define stream_pcm_begin ln_n58_pcm_begin
#define stream_pcm_rearm ln_n58_pcm_rearm
#define stream_pcm_stop ln_n58_pcm_stop
#define stream_pcm_status ln_n58_pcm_status
#define stream_pcm_interrupt ln_n58_pcm_interrupt
#include "hal/common/pcm_stream.inc"
static uint32_t control_phase,control_rate,control_result,control_epoch;
static uint32_t requested_feedback_rate(uint32_t value){
    static const uint32_t rates[]={8000,11025,12000,16000,22050,24000,32000,44100,48000};
    return value==1u?44100u:value>=0x1000u&&value<0x1009u?rates[value-0x1000u]:0;
}
static uint32_t register_snapshot[14];
void ln_n58_audio_register_diagnostics(uint32_t out[14]){
    for(unsigned n=0;n<14;n++)out[n]=register_snapshot[n];
}
static void capture_registers(uint32_t snapshot[14]){
    static const uint8_t registers[12]={1,2,3,4,5,7,8,0x0f,0x10,0x11,0x1a,0x1b};
    for(unsigned n=0;n<14;n++)snapshot[n]=0;
    snapshot[1]=codec_admitted;
    if(!codec_admitted)return;
    for(unsigned n=0;n<12;n++){
        uint8_t value;if(!codec_read(registers[n],&value))break;
        snapshot[0]|=1u<<n;snapshot[2+n]=value;
    }
}
static void capture_initial(void){
    /* Foreground only, before the stream owner can arm DMA. Later error
     * cleanup may change mute/clock state, so keep this capture separate. */
    capture_registers(initial_codec);
    const uint32_t addresses[]={0x3c500048u,0x3c50004cu,0x3c500058u,
        0x3c500068u,0x3c50006cu,0x3c50000cu,0x3cf00000u,0x3cf00020u,
        0x3cf00040u,0x3cf00044u,0x3cf00160u,0x3cf00164u,0x3cf00388u,0x3ca00000u};
    for(unsigned n=0;n<14;n++)initial_clocks[n]=REG(addresses[n]);
}
bool ln_n58_audio_request(uint32_t rate){
    struct ln_audio_status audio;ln_audio_snapshot(&audio);
    bool headphones=false,feedback=requested_feedback_rate(rate)!=0,probe=rate==2u;
    if(feedback&&(!ln_n58_board_headphones(&headphones)||!headphones))return false;
    if(control_phase==1||control_phase==2||control_epoch==UINT32_MAX||
       audio.playing||audio.queued||!ln_n58_pcm_idle()||
       (rate&&(audio.initialized||(!feedback&&!probe&&!speed(rate)))))return false;
    for(unsigned n=0;n<14;n++)initial_codec[n]=initial_clocks[n]=0;
    control_epoch++;control_rate=rate;control_result=0;control_phase=1;return true;
}
void ln_n58_audio_control_poll(void){
    if(control_phase!=1)return;
    control_phase=2;
    struct ln_audio_status audio;ln_audio_snapshot(&audio);
    bool feedback=requested_feedback_rate(control_rate)!=0,headphones=false;
    if(audio.playing||audio.queued||!ln_n58_pcm_idle()||
       (control_rate&&audio.initialized)||
       (feedback&&(!ln_n58_board_headphones(&headphones)||!headphones))){
        control_phase=4;return;
    }
    bool ok;
    if(feedback){
        /* The normal bounded UI feedback path, at a conservative gain. It
         * supplies no host PCM, cannot interrupt music, and needs a live jack
         * sample both at enqueue and execution. Result means started only;
         * interrupt/fault counters and physical listening qualify output. */
        feedback_rate=requested_feedback_rate(control_rate);
        ln_audio_click(0,1,-400);feedback_rate=44100u;ln_audio_snapshot(&audio);
        capture_registers(register_snapshot);
        ok=audio.initialized&&!audio.fault;
    }else if(control_rate==2u){
        ok=ln_audio_init(44100u);
        if(ok)ok=ln_n58_pcm_serial_probe();
        capture_registers(register_snapshot);
    }else ok=control_rate?ln_audio_init(control_rate):ln_audio_stop();
    control_result=ok?1u:0;control_phase=ok?3u:4u;
}
void ln_n58_audio_diagnostics(uint32_t out[14]){
    struct ln_audio_status audio;ln_audio_snapshot(&audio);
    const uint32_t values[]={control_phase,control_rate,control_result,control_epoch,
        audio.rate,audio.initialized,audio.playing,audio.paused,audio.fault,
        audio.queued,audio.consumed,audio.interrupts,audio.underruns,!ln_n58_pcm_idle()};
    for(unsigned n=0;n<14;n++)out[n]=values[n];
}
void ln_n58_audio_timing_diagnostics(uint32_t out[14]){
    struct ln_audio_status audio;ln_audio_snapshot(&audio);
    const uint32_t values[]={audio.silence_frames,audio.submitted,audio.max_irq_us,
        audio.fifo_empty_irqs,audio.max_completion_interval_us,audio.max_completion_late_us,
        audio.last_irq_us,audio.free_frames,audio.inflight_consumed,
        (uint32_t)audio.volume_db_tenths,audio.rate,audio.interrupts,audio.fault,0};
    for(unsigned n=0;n<14;n++)out[n]=values[n];
}
void ln_n58_music_diagnostics(uint32_t out[14]){
    struct ln_player_status player;ln_player_snapshot(&player);
    const uint32_t values[]={ln_music_library_status(),(uint32_t)ln_music_library_error(),
        ln_music_library_count(),ln_music_library_group_count(),ln_music_library_verified_bytes(),
        player.phase,player.error,player.rate,player.decoded,player.rendered,player.underruns,
        (uint32_t)player.frames,(uint32_t)(player.frames>>32),player.next_phase};
    for(unsigned n=0;n<14;n++)out[n]=values[n];
}
