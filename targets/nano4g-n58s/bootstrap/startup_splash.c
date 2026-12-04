/* Early startup frame through the qualified bounded B3 bus and native board
 * drivers. No USB, NAND, DMA, IRQ or startup selection owner is added.
 * Font license: sdk/assets/FONT-LICENSE.txt. Band storage is never reused
 * before synchronous FIFO retirement; both pixel waits and turns are bounded. */
#include "hal/s5l8720/lcd_bus.h"
#include "hal/arm1176/state.h"
#include "targets/nano4g-n58s/board.h"
#include "hal/s5l8720/timer.h"
#include "hal/s5l8720/i2c.h"
#include "startup_splash_font.h"
static uint16_t band[240*8] __attribute__((section(".dram.display"),aligned(32)));
static bool pixels,panel_changed;
static uint8_t saved_power;
static bool submit(unsigned top,unsigned height){
    uint8_t columns[]={0,0,0,239},rows[]={(uint8_t)(top>>8),(uint8_t)top,(uint8_t)((top+height-1u)>>8),(uint8_t)(top+height-1u)};
    if(!ln_s5l8720_lcd_command(0x2a,columns,4)||!ln_s5l8720_lcd_command(0x2b,rows,4)||
       !ln_s5l8720_lcd_command(0x2c,0,0)||!ln_s5l8720_lcd_pixels_begin())return false;
    pixels=true;unsigned at=0,total=240u*height;uint32_t start=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<10000u&&at<total;budget++){
        unsigned written,take=total-at;if(take>512u)take=512u;
        if(!ln_s5l8720_lcd_write(band+at,take,&written)||written>take)return false;
        at+=written;if(ln_s5l8720_time_us()-start>=400000u)return false;
    }
    if(at!=total||!ln_s5l8720_lcd_pixels_end())return false;
    pixels=false;return true;
}
static void text(unsigned top,unsigned first,const uint8_t *message,unsigned width,uint16_t color){
    unsigned left=(240u-width)/2u;
    for(;*message;message++){
        unsigned glyph=*message-1u;
        for(unsigned y=0;y<20u;y++)if(top+y>=first&&top+y<first+8u)
            for(unsigned x=0;x<22u&&left+x<240u;x++)
                if(startup_rows[glyph][y/2u]&(1u<<(x/2u)))
                    band[(top+y-first)*240u+left+x]=color;
        left+=startup_advances[glyph]*2u;
    }
}
bool ln_n58_startup_splash_close(void){
    bool light=ln_n58_board_light_restore(),panel=true;
    if(ln_s5l8720_lcd_active()){
        if(pixels){panel=ln_s5l8720_lcd_pixels_end();if(panel)pixels=false;}
        if(panel_changed){
            if(!(saved_power&4u))panel=ln_s5l8720_lcd_command(0x28,0,0)&&panel;
            if(!(saved_power&0x10u))panel=ln_s5l8720_lcd_command(0x10,0,0)&&panel;
            if(panel)panel_changed=false;
        }
        panel=ln_s5l8720_lcd_close()&&panel;
    }
    bool bus=!ln_s5l8720_i2c_active()||ln_s5l8720_i2c_recover();
    bool cache=ln_arm1176_instruction_cache_disable();
    return light&&panel&&bus&&cache;
}
bool ln_n58_startup_splash_begin(void){
    uint8_t identity[4],format,power;
    if(!ln_arm1176_instruction_cache_enable()||!ln_s5l8720_time_init()||!ln_s5l8720_lcd_open()||
       !ln_s5l8720_lcd_read(4,identity,4)||identity[1]!=0x38||identity[2]!=0xb3||
       !ln_s5l8720_lcd_read(0x0a,&saved_power,1)||!ln_s5l8720_lcd_read(0x0c,&format,1)||
       (format!=6&&format!=0x66))return false;
    panel_changed=true;
    if(!ln_s5l8720_lcd_command(0x11,0,0)||!ln_s5l8720_delay_us(120000u)||
       !ln_s5l8720_lcd_read(0x0a,&power,1)||!(power&0x10u))return false;
    for(unsigned top=0;top<320u;top+=8u){
        for(unsigned n=0;n<240u*8u;n++)band[n]=0x0841;
        text(122,top,startup_title,62,0xffff);text(166,top,startup_check,172,0xad75);
        if(!submit(top,8))return false;
    }
    if(!ln_s5l8720_lcd_command(0x29,0,0)||!ln_s5l8720_lcd_read(0x0a,&power,1)||
       (power&0x14u)!=0x14u||!ln_n58_board_light_open())return false;
    return true;
}
