/* Portrait early-boot/fault presentation through the actual native display
 * service. No host framebuffer, COP worker or landscape image is substituted.
 * The shared font retains its license in sdk/assets/FONT-LICENSE.txt. */
#include "hal/api/platform.h"
#include "hal/api/display.h"
#include "hal/s5l8720/timer.h"
#include "ui/profiles/color320/boot_font.h"
_Static_assert(LINNET_UI_WIDTH==240&&LINNET_UI_HEIGHT==320,"N58 portrait boot canvas required");
static bool drain(void){
    uint32_t began=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<1000000u;budget++){
        if(!ln_display_busy())return true;
        if(!ln_display_service(256)||ln_s5l8720_time_us()-began>=400000u)return false;
    }
    return false;
}
static uint16_t *canvas(uint16_t color){
    if(!drain())return 0;
    uint16_t *frame=ln_display_framebuffer();
    if(!frame){
        if(!ln_display_quiesce()||!ln_display_init())return 0;
        frame=ln_display_framebuffer();
    }
    if(!frame)return 0;
    for(uint32_t n=0;n<LINNET_DISPLAY_PIXELS;n++)frame[n]=color;
    return frame;
}
static void text(uint16_t *frame,unsigned top,const char *message,uint16_t color){
    unsigned width=0;
    for(const char *p=message;*p;p++)if(*p>=32&&*p<=126)width+=advances[(unsigned)*p-32]*2u;
    unsigned left=width<LINNET_UI_WIDTH?(LINNET_UI_WIDTH-width)/2u:0;
    for(;*message&&left<LINNET_UI_WIDTH;message++){
        if(*message<32||*message>126)continue;
        unsigned glyph=(unsigned)*message-32;
        for(unsigned y=0;y<LINNET_BOOT_FONT_ROWS*2u&&top+y<LINNET_UI_HEIGHT;y++)
            for(unsigned x=0;x<22&&left+x<LINNET_UI_WIDTH;x++)
                if(ln_boot_font_row(glyph,y/2)&(1u<<(x/2)))frame[(top+y)*LINNET_UI_WIDTH+left+x]=color;
        left+=advances[glyph]*2u;
    }
}
static bool publish(void){
    return ln_display_damage(0,0,LINNET_UI_WIDTH,LINNET_UI_HEIGHT)&&ln_display_present()&&drain();
}
bool ln_lcd_fill(uint16_t color){return canvas(color)&&publish();}
bool ln_lcd_boot(void){
    uint16_t *frame=canvas(0x0841);if(!frame)return false;
    text(frame,122,"Linnet",0xffff);text(frame,166,"Starting",0xad75);return publish();
}
#ifdef LINNET_N58_RECOVERY_CANDIDATE
bool ln_lcd_startup(unsigned state){
    static const char *const messages[]={"Checking storage","Preparing storage","Loading Linnet"};
    if(state>=3u)return false;
    uint16_t *frame=canvas(0x0841);if(!frame)return false;
    text(frame,122,"Linnet",0xffff);text(frame,166,messages[state],0xad75);
    return publish();
}
bool ln_lcd_recovery(unsigned state){
    if(state>2u)return false;
    uint16_t *frame=canvas(0x0841);if(!frame)return false;
    text(frame,90,"Linnet Recovery",0xffff);
    text(frame,140,state==1u?"Checking storage":state==2u?"Storage recovered":"Connect to",0xad75);
    if(state!=1u)text(frame,176,"Media Manager",0xad75);
    text(frame,240,"Keep USB connected",0xad75);return publish();
}
#endif
bool ln_lcd_boot_apple(void){
    uint16_t *frame=canvas(0xffff);if(!frame)return false;
    text(frame,122,"Apple iPod",0);text(frame,166,"Starting",0x4208);return publish();
}
bool ln_lcd_boot_menu(uint32_t available,uint32_t selected,bool starting){
    static const char *const names[]={"Linnet",0,"Apple firmware"};
    if((available&~0x5u)||selected<1||selected>3||!names[selected-1])return false;
    uint16_t *frame=canvas(0x0841);if(!frame)return false;
    if(starting){
        text(frame,122,names[selected-1],0xffff);text(frame,166,"Starting",0xad75);
    }else{
        text(frame,32,"Choose startup",0xffff);
        if(!available)text(frame,142,"Checking files",0xad75);
        unsigned row=0;
        for(unsigned choice=1;choice<=3;choice++)if(available&(1u<<(choice-1))){
            unsigned top=56+40u*row++;
            uint16_t background=choice==selected?0x118a:0x10a4;
            for(unsigned y=top;y<top+36;y++)
                for(unsigned x=12;x<228;x++)frame[y*LINNET_UI_WIDTH+x]=background;
            text(frame,top+7,names[choice-1],choice==selected?0xffff:0xad75);
        }
        text(frame,264,"Wheel: choose",0xad75);text(frame,288,"Center: start",0xad75);
    }
    return publish();
}
bool ln_lcd_fault(uint32_t reason,const uint8_t build[32]){
    uint16_t *frame=canvas(0x7800);if(!frame)return false;
    static const char hex[]="0123456789ABCDEF";
    char code[]="Error 00000000",identity[]="Build 00000000";
    for(unsigned n=0;n<8;n++)code[6+n]=hex[(reason>>(28-4*n))&15u];
    text(frame,88,"Startup error",0xffff);text(frame,130,code,0xffff);
    if(build){
        for(unsigned n=0;n<4;n++){
            identity[6+2*n]=hex[build[n]>>4];identity[7+2*n]=hex[build[n]&15u];
        }
        text(frame,172,identity,0xffff);
    }
    text(frame,244,"Connect USB",0xffff);return publish();
}
#if !defined(LINNET_PROFILE_RELEASE)
void ln_lcd_diagnostics(uint32_t out[8]){
    if(!out)return;
    struct ln_display_metrics m;ln_display_get_metrics(&m);
    out[0]=ln_display_init_error();out[1]=ln_display_busy();
    out[2]=ln_display_snapshot_crc32();out[3]=m.frames_submitted;
    out[4]=m.frames_completed;out[5]=m.last_error;out[6]=m.max_present_us;
    out[7]=ln_s5l8720_time_us();
}
#endif
