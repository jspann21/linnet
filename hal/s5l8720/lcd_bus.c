/* Linnet's native S5L8720 serial LCD bus. Register facts were qualified by
 * the owned N58 identity and staged-display diagnostics. No DMA, IRQ, PLL,
 * panel vendor program, or unrelated GPIO/clock policy is installed here. */
#include "lcd_bus.h"
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define LCD(o) REG(0x38300000u+(o))
static struct {
    bool active,pixels;
    uint32_t clock,gate0,gate4,pins3,pins4,levels4,mode,timing;
} bus;
static uint32_t read_trace[4];
static uint32_t read_context[8];
void ln_s5l8720_lcd_read_context(uint32_t out[8]){
    if(out)for(unsigned n=0;n<8;n++)out[n]=read_context[n];
}
void ln_s5l8720_lcd_read_trace(uint32_t out[4]){
    if(out)for(unsigned n=0;n<4;n++)out[n]=read_trace[n];
}
static __attribute__((noinline)) bool ready_wait(uint32_t mask,uint32_t value){
    uint32_t began=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<1000000u;budget++){
        if((LCD(0x1c)&mask)==value)return true;
        if(!(budget&255u)&&ln_s5l8720_time_us()-began>=2000u)return false;
    }
    return false;
}
/* Immediate-ready pixels need only one volatile status read. The original
 * bounded wait remains out of line, entered only after that first miss. */
static inline __attribute__((always_inline)) bool ready(uint32_t mask,uint32_t value){
    return (LCD(0x1c)&mask)==value||ready_wait(mask,value);
}
static bool mode(uint32_t value){
    if(!bus.active||!ready(2,2))return false;
    LCD(0)=value;ln_arm1176_barrier();
    return true;
}
bool ln_s5l8720_lcd_active(void){return bus.active;}
bool ln_s5l8720_lcd_close(void){
    if(!bus.active)return true;
    /* A failed restoration retains ownership. Re-enable only our two gates
     * before a retry; never read a controller whose clock may be gated. */
    REG(0x3c500048u)&=~2u;REG(0x3c50006cu)&=~(1u<<16);
    ln_arm1176_barrier();
    bool ok=ready(2,2);
    if(!ok)return false;
    LCD(0)=bus.mode;ok=LCD(0)==bus.mode;
    LCD(0x20)=bus.timing;ok=(LCD(0x20)==bus.timing)&&ok;
    REG(0x3c500008u)=(REG(0x3c500008u)&0xffff0000u)|(bus.clock&0xffffu);
    REG(0x3cf00060u)=bus.pins3;REG(0x3cf00080u)=bus.pins4;
    uint32_t outputs=0;
    for(unsigned pin=0;pin<8;pin++){
        unsigned function=(bus.pins4>>(4*pin))&15u;
        if(function==1||function==14||function==15)outputs|=1u<<pin;
    }
    if(outputs)REG(0x3cf00084u)=(REG(0x3cf00084u)&~outputs)|(bus.levels4&outputs);
    ok=ok&&((REG(0x3c500008u)^bus.clock)&0xffffu)==0&&
       REG(0x3cf00060u)==bus.pins3&&REG(0x3cf00080u)==bus.pins4&&
       ((REG(0x3cf00084u)^bus.levels4)&outputs)==0;
    /* In particular, never restore all of bank 4 over the SDRAM retention
     * gate or a timer clock acquired while this display session was active. */
    if(!ok)return false;
    REG(0x3c50006cu)=(REG(0x3c50006cu)&~(1u<<16))|(bus.gate4&(1u<<16));
    REG(0x3c500048u)=(REG(0x3c500048u)&~2u)|(bus.gate0&2u);
    ok=ok&&((REG(0x3c50006cu)^bus.gate4)&(1u<<16))==0&&
       ((REG(0x3c500048u)^bus.gate0)&2u)==0;
    if(ok){bus.active=false;bus.pixels=false;}
    return ok;
}
bool ln_s5l8720_lcd_open(void){
    if(bus.active||!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init())return false;
    bus.clock=REG(0x3c500008u);bus.gate0=REG(0x3c500048u);bus.gate4=REG(0x3c50006cu);
    bus.pins3=REG(0x3cf00060u);bus.pins4=REG(0x3cf00080u);bus.levels4=REG(0x3cf00084u);
    REG(0x3cf00060u)=(bus.pins3&15u)|0x33333330u;REG(0x3cf00080u)=0xff333e33u;
    REG(0x3c500048u)&=~2u;REG(0x3c50006cu)&=~(1u<<16);
    REG(0x3c500008u)=(bus.clock&0xffff0000u)|15u;
    ln_arm1176_barrier();
    /* The controller clock is live before its registers are sampled. */
    (void)ln_s5l8720_delay_us(10000);
    bus.mode=LCD(0);bus.timing=LCD(0x20);bus.active=true;bus.pixels=false;
    if(!mode(0x41100db8u)||!ln_s5l8720_delay_us(50))goto fail;
    REG(0x3c500008u)=(REG(0x3c500008u)&0xffff0000u)|0x800fu;LCD(0x20)=0x11;
    if(mode(0x41000c20u)&&ln_s5l8720_delay_us(50))return true;
fail:
    (void)ln_s5l8720_lcd_close();return false;
}
bool ln_s5l8720_lcd_command(uint8_t command,const uint8_t *data,uint32_t bytes){
    if(!bus.active||bus.pixels||bytes>16u||(bytes&&!data)||!mode(0x41000c20u)||!ready(0x10,0))return false;
    LCD(4)=command;
    for(uint32_t n=0;n<bytes;n++){if(!ready(0x10,0))return false;LCD(0x40)=data[n];}
    return ready(2,2);
}
bool ln_s5l8720_lcd_read(uint8_t command,uint8_t *data,uint32_t bytes){
    if(!data||!bytes||bytes>4u||!ln_s5l8720_lcd_command(command,0,0))return false;
    for(unsigned n=0;n<4;n++)read_trace[n]=0;
    for(uint32_t n=0;n<bytes;n++){
        if(!ready(2,2))return false;LCD(0x10)=0;
        if(!ready(1,1))return false;
        uint32_t raw=LCD(0x14);read_trace[n]=raw;data[n]=(uint8_t)(raw>>1);
    }
    read_context[0]=REG(0x3c500008u);read_context[1]=LCD(0);
    read_context[2]=LCD(0x20);read_context[3]=REG(0x3cf00060u);
    read_context[4]=REG(0x3cf00080u);read_context[5]=REG(0x3c500048u);
    read_context[6]=REG(0x3c50006cu);read_context[7]=LCD(0x1c);
    return true;
}
bool ln_s5l8720_lcd_pixels_begin(void){
    if(bus.pixels||!mode(0x41100db8u))return false;
    bus.pixels=true;return true;
}
bool ln_s5l8720_lcd_pixel(uint16_t pixel){
    if(!bus.active||!bus.pixels||!ready(0x10,0))return false;
    LCD(0x40)=pixel;return true;
}
bool ln_s5l8720_lcd_write_timed(const uint16_t *pixels,uint32_t count,uint32_t *written,uint32_t began){
    if(!written)return false;
    *written=0;
    if(!bus.active||!bus.pixels||!pixels||!count||count>512u)return false;
    for(uint32_t n=0;n<count;n++){
        if(!ready(0x10,0))return false;
        LCD(0x40)=pixels[n];*written=n+1u;
        /* Keep the FIFO fast path free of unrelated MMIO. Sixteen pixels
         * bound the deadline observation interval; no CPU-rate assumption. */
        if((n&15u)==15u&&ln_s5l8720_time_us()-began>=1000u)break;
    }
    return true;
}
bool ln_s5l8720_lcd_write(const uint16_t *pixels,uint32_t count,uint32_t *written){
    if(!written)return false;
    *written=0;
    if(!bus.active||!bus.pixels||!pixels||!count||count>512u)return false;
    return ln_s5l8720_lcd_write_timed(pixels,count,written,ln_s5l8720_time_us());
}
bool ln_s5l8720_lcd_pixels_end(void){
    if(!bus.active||!bus.pixels||!mode(0x41000c20u))return false;
    bus.pixels=false;return true;
}
