/* Original bounded Nano LCD identity/status probe. No panel initialization,
 * gamma, rail, reset or NAND commands.
 * Controller/generator state is restored before returning. Hardware facts and
 * the four reference ID variants are recorded in the target's panels.toml. */
#include <stdint.h>
#include <stdbool.h>
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define LCD(o) REG(0x38300000u+(o))
static void put32(uint8_t *out,uint32_t value){for(unsigned n=0;n<4;n++)out[n]=(uint8_t)(value>>(8*n));}
static bool ready(uint32_t mask,uint32_t value){
    for(unsigned n=0;n<1000000;n++)if((LCD(0x1c)&mask)==value)return true;
    return false;
}
static void probe(uint8_t out[64],bool active,unsigned command){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','L','C','D','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    uint32_t gates0=REG(0x3c500048u),gates4=REG(0x3c50006cu),clock=REG(0x3c500008u);
    put32(out+12,gates0);put32(out+16,gates4);put32(out+20,clock);
    if(!active)return;
    uint32_t pins_a=REG(0x3cf00060u),pins_b=REG(0x3cf00080u),levels_b=REG(0x3cf00084u);
    put32(out+44,pins_a);put32(out+48,pins_b);put32(out+52,255);
    put32(out+56,3);put32(out+60,4);
    /* Board boot configuration for the LCD pin group: alternate functions
     * and its discrete low/high boot levels. Preserve I2C0's group-3 pin zero. */
    REG(0x3cf00060u)=(pins_a&15u)|0x33333330u;
    REG(0x3cf00080u)=0xff333e33u;
    REG(0x3c500048u)=gates0&~2u;REG(0x3c50006cu)=gates4&~(1u<<16);
    /* OSC / 16: use the 24 MHz reference, without changing any PLL or CPU clock. */
    REG(0x3c500008u)=(clock&0xffff0000u)|15u;
    for(volatile unsigned n=0;n<10000;n++){}
    uint32_t mode=LCD(0),phase=LCD(0x20),status=2,restored=0;bool changed=false;
    put32(out+24,mode);put32(out+28,LCD(0x1c));
    if((REG(0x3c500008u)&0xffffu)!=15u)goto done;
    status=3;if(!ready(2,2))goto done;
    LCD(0)=0x41100db8u;changed=true;
    for(volatile unsigned n=0;n<1000;n++){}
    /* Park the serial pixel clock before switching to command/read mode. */
    REG(0x3c500008u)=(clock&0xffff0000u)|0x800fu;
    status=2;if((REG(0x3c500008u)&0xffffu)!=0x800fu)goto done;
    LCD(0x20)=0x11;
    status=3;if(!ready(2,2))goto done;
    LCD(0)=0x41000c20u;
    for(volatile unsigned n=0;n<1000;n++){}
    status=4;if(!ready(0x10,0))goto done;
    LCD(4)=command;
    for(unsigned byte=0;byte<4;byte++){
        status=5;if(!ready(2,2))goto done;
        LCD(0x10)=0;if(!ready(1,1))goto done;
        out[32+byte]=(uint8_t)(LCD(0x14)>>1);
    }
    status=1;
done:
    put32(out+36,LCD(0x1c));
    LCD(0x20)=phase;if(LCD(0x20)==phase)restored|=64;
    if(!changed)restored|=8;
    else if(ready(2,2)){LCD(0)=mode;if(LCD(0)==mode)restored|=8;}
    REG(0x3c500008u)=clock;if(REG(0x3c500008u)==clock)restored|=1;
    REG(0x3cf00060u)=pins_a;if(REG(0x3cf00060u)==pins_a)restored|=16;
    REG(0x3cf00080u)=pins_b;if(REG(0x3cf00080u)==pins_b)restored|=32;
    /* PDAT samples live inputs. Only previously driven GPIO outputs have
     * restorable levels; a changed input is not a configuration failure. */
    uint32_t outputs=0;
    for(unsigned pin=0;pin<8;pin++){
        unsigned function=(pins_b>>(pin*4))&15u;
        if(function==1||function==14||function==15)outputs|=1u<<pin;
    }
    if(outputs)REG(0x3cf00084u)=(REG(0x3cf00084u)&~outputs)|(levels_b&outputs);
    if((REG(0x3cf00084u)&outputs)==(levels_b&outputs))restored|=128;
    REG(0x3c50006cu)=gates4;if(REG(0x3c50006cu)==gates4)restored|=4;
    REG(0x3c500048u)=gates0;if(REG(0x3c500048u)==gates0)restored|=2;
    if(status==1&&restored!=255)status=6;
    put32(out+8,status);put32(out+40,restored);
}
void ln_n58_lcd_probe(uint8_t out[64],bool active){probe(out,active,4);}
void ln_n58_lcd_status(uint8_t out[64],unsigned command){
    /* DCS power, address, pixel, display, signal and diagnostic status. */
    if(command<0x0a||command>0x0f)return;
    probe(out,true,command);
}
