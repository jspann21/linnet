/* Original staged Nano display diagnostic. Every USB request is bounded to
 * eight rows. Host waits cover panel wake timing; no CPU-clock delay loops.
 * Keep board signals driven until explicit cleanup. Read-only probes may
 * restore their own nested snapshots without ending this session.
 * This uses standard DCS commands and inherited panel configuration, not
 * a qualified cold-init program. Unknown/unqualified panel families fail. */
#include <stdint.h>
#include <stdbool.h>
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define LCD(o) REG(0x38300000u+(o))
static struct {
    bool active,reset;
    unsigned row,phase;
    uint8_t id[4],power,pixel;
    uint32_t clock,gate0,gate4,pins3,pins4,levels4,mode,timing;
} view;
bool ln_n58_lcd_pattern_active(void){return view.active;}
static void put32(uint8_t *p,uint32_t v){for(unsigned n=0;n<4;n++)p[n]=(uint8_t)(v>>(8*n));}
static bool ready(uint32_t mask,uint32_t value){
    for(unsigned n=0;n<1000000;n++)if((LCD(0x1c)&mask)==value)return true;
    return false;
}
static bool mode(uint32_t value){if(!ready(2,2))return false;LCD(0)=value;return true;}
static bool send(unsigned cmd,const uint8_t *p,unsigned bytes){
    if(!ready(0x10,0))return false;LCD(4)=cmd;
    for(unsigned n=0;n<bytes;n++){if(!ready(0x10,0))return false;LCD(0x40)=p[n];}
    return true;
}
static bool read(unsigned cmd,uint8_t *p,unsigned bytes){
    if(!mode(0x41000c20u)||!send(cmd,0,0))return false;
    for(unsigned n=0;n<bytes;n++){
        if(!ready(2,2))return false;LCD(0x10)=0;
        if(!ready(1,1))return false;p[n]=(uint8_t)(LCD(0x14)>>1);
    }
    return true;
}
static uint32_t close_bus(void){
    uint32_t mask=0;
    if(ready(2,2)){LCD(0)=view.mode;if(LCD(0)==view.mode)mask|=8;}
    LCD(0x20)=view.timing;if(LCD(0x20)==view.timing)mask|=64;
    REG(0x3c500008u)=view.clock;if(REG(0x3c500008u)==view.clock)mask|=1;
    REG(0x3cf00060u)=view.pins3;if(REG(0x3cf00060u)==view.pins3)mask|=16;
    REG(0x3cf00080u)=view.pins4;if(REG(0x3cf00080u)==view.pins4)mask|=32;
    uint32_t outputs=0;
    for(unsigned pin=0;pin<8;pin++){
        unsigned f=(view.pins4>>(4*pin))&15u;
        if(f==1||f==14||f==15)outputs|=1u<<pin;
    }
    if(outputs)REG(0x3cf00084u)=(REG(0x3cf00084u)&~outputs)|(view.levels4&outputs);
    if((REG(0x3cf00084u)&outputs)==(view.levels4&outputs))mask|=128;
    REG(0x3c50006cu)=view.gate4;if(REG(0x3c50006cu)==view.gate4)mask|=4;
    REG(0x3c500048u)=view.gate0;if(REG(0x3c500048u)==view.gate0)mask|=2;
    if(mask==255)view.active=false;
    return mask;
}
static bool open_bus(void){
    view.clock=REG(0x3c500008u);view.gate0=REG(0x3c500048u);view.gate4=REG(0x3c50006cu);
    view.pins3=REG(0x3cf00060u);view.pins4=REG(0x3cf00080u);view.levels4=REG(0x3cf00084u);
    REG(0x3cf00060u)=(view.pins3&15u)|0x33333330u;REG(0x3cf00080u)=0xff333e33u;
    REG(0x3c500048u)=view.gate0&~2u;REG(0x3c50006cu)=view.gate4&~(1u<<16);
    REG(0x3c500008u)=(view.clock&0xffff0000u)|15u;
    for(volatile unsigned n=0;n<10000;n++){}
    view.mode=LCD(0);view.timing=LCD(0x20);view.active=true;view.reset=false;view.row=0;view.phase=1;
    if(!mode(0x41100db8u))return false;
    REG(0x3c500008u)=(view.clock&0xffff0000u)|0x800fu;LCD(0x20)=0x11;
    return mode(0x41000c20u);
}
void ln_n58_lcd_pattern(unsigned action,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','D','S','P','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    unsigned status=64;uint32_t restored=0;
    if(action==3){
        status=1;
        if(view.active){uint8_t power;if(!read(0x0a,&power,1))status=5;else out[24]=power;}
        goto done;
    }
    if(!action||action==5){
        if(view.active)goto done;
        status=2;if(!open_bus())goto cleanup;
        status=3;if(!read(4,view.id,4))goto cleanup;
        status=64;if(view.id[1]!=0x38||view.id[2]!=0xb3)goto cleanup;
        status=3;if(!read(0x0a,&view.power,1)||!read(0x0c,&view.pixel,1))goto cleanup;
        if(action==5){
            status=4;if(!send(1,0,0)||!ready(2,2))goto cleanup;
            view.reset=true;status=1;goto done;
        }
        status=64;if(view.pixel!=6&&view.pixel!=0x66)goto cleanup;
        status=4;if(!send(0x11,0,0)||!ready(2,2))goto cleanup;
        view.phase=2;status=1;goto done;
    }
    if(!view.active)goto done;
    if(action==6&&view.phase==1&&view.reset){
        uint8_t identity[4];status=3;
        if(!read(4,identity,4)||!read(0x0c,&view.pixel,1))goto done;
        status=64;
        for(unsigned n=0;n<4;n++)if(identity[n]!=view.id[n])goto done;
        if(view.pixel!=6&&view.pixel!=0x66)goto done;
        status=4;if(!send(0x11,0,0)||!ready(2,2))goto done;
        view.phase=2;status=1;goto done;
    }
    if(action==4){
        bool stopped=mode(0x41000c20u);
        if(!(view.power&4u))stopped=send(0x28,0,0)&&stopped;
        if(!(view.power&0x10u))stopped=send(0x10,0,0)&&stopped;
        restored=close_bus();status=stopped&&restored==255?1:6;goto done;
    }
    if(action==1){
        if(view.phase!=2||view.row>=320)goto done;
        uint8_t columns[]={0,0,0,239},rows[]={view.row>>8,view.row,0,0};
        unsigned end=view.row+7;rows[2]=(uint8_t)(end>>8);rows[3]=(uint8_t)end;
        status=4;
        if(!mode(0x41000c20u)||!send(0x2a,columns,4)||!send(0x2b,rows,4)||
           !send(0x2c,0,0)||!mode(0x41100db8u))goto done;
        static const uint16_t colors[]={0xffff,0xffe0,0x07ff,0x07e0,0xf81f,0xf800,0x001f,0};
        for(unsigned y=view.row;y<=end;y++){
            unsigned stripe=0,next=30;
            for(unsigned x=0;x<240;x++){
                if(x==next){stripe++;next+=30;}
                status=5;if(!ready(0x10,0))goto done;
                LCD(0x40)=(!x||x==239||!y||y==319)?0xffff:colors[stripe];
            }
        }
        if(!mode(0x41000c20u))goto done;
        view.row=end+1;status=1;goto done;
    }
    if(action==2&&view.phase==2&&view.row==320){
        status=4;if(!mode(0x41000c20u)||!send(0x29,0,0)||!ready(2,2))goto done;
        view.phase=3;status=1;goto done;
    }
    goto done;
cleanup:
    if(view.active)restored=close_bus();
done:
    put32(out+8,status);put32(out+12,view.active?view.phase:0);put32(out+16,view.row);
    put32(out+20,view.active?1:0);out[25]=view.pixel;out[26]=view.power;out[27]=view.reset?1:0;
    put32(out+28,restored);for(unsigned n=0;n<4;n++)out[32+n]=view.id[n];
}
