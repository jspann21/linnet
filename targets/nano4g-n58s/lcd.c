/* Native B3 panel state machine, owned by Linnet. Standard DCS commands and
 * bus sequencing come from local identity/color-bar qualification. A timer
 * deadline replaces the diagnostic's host-supplied sleep-out delay. */
#include "lcd.h"
#include "hal/s5l8720/lcd_bus.h"
#include "hal/s5l8720/timer.h"
static struct ln_n58_panel_status state;
#define LN_N58_PANEL_SETTLE_US 120000u
static uint32_t power_deadline,pixel_count;
static bool resume_requested,resuming;
static const uint16_t *source;
static uint32_t source_width,source_stride;
static void fail(uint32_t error){state.error=error;state.phase=LN_N58_PANEL_FAILED;}
bool ln_n58_panel_active(void){return ln_s5l8720_lcd_active();}
static bool sleep_out(void){
    if(!ln_s5l8720_lcd_command(0x11,0,0)){fail(5);return false;}
    power_deadline=ln_s5l8720_time_us()+LN_N58_PANEL_SETTLE_US;
    state.phase=LN_N58_PANEL_WAKING;return true;
}
bool ln_n58_panel_begin(void){
    if(ln_n58_panel_active())return false;
    state=(struct ln_n58_panel_status){0};source=0;pixel_count=0;
    resume_requested=resuming=false;
    if(!ln_s5l8720_lcd_open()){fail(1);return false;}
    if(!ln_s5l8720_lcd_read(4,state.identity,4)){fail(2);goto failed;}
    if(state.identity[1]!=0x38||state.identity[2]!=0xb3){fail(3);goto failed;}
    if(!ln_s5l8720_lcd_read(0x0a,&state.power,1)||
       !ln_s5l8720_lcd_read(0x0c,&state.pixel_format,1)){fail(2);goto failed;}
    if(state.pixel_format!=6&&state.pixel_format!=0x66){fail(4);goto failed;}
    if(sleep_out())return true;
failed:
    (void)ln_s5l8720_lcd_close();return false;
}
void ln_n58_panel_poll(uint32_t pixel_budget){
    if(state.phase==LN_N58_PANEL_SLEEPING){
        if((int32_t)(ln_s5l8720_time_us()-power_deadline)<0)return;
        uint8_t power;
        if(!ln_s5l8720_lcd_read(0x0a,&power,1)){fail(2);return;}
        if(power&0x14u){fail(10);return;}
        state.phase=LN_N58_PANEL_ASLEEP;
    }
    if(state.phase==LN_N58_PANEL_ASLEEP&&resume_requested){
        resume_requested=false;resuming=true;
        (void)sleep_out();return;
    }
    if(state.phase==LN_N58_PANEL_WAKING){
        if((int32_t)(ln_s5l8720_time_us()-power_deadline)<0)return;
        uint8_t power;
        if(!ln_s5l8720_lcd_read(0x0a,&power,1)){fail(2);return;}
        if(!(power&0x10u)){fail(6);return;}
        /* Keep a resumed panel blank while the first new frame is queued. */
        if(resuming&&(power&4u)){
            if(!ln_s5l8720_lcd_command(0x28,0,0)||!ln_s5l8720_lcd_read(0x0a,&power,1)||
               (power&0x14u)!=0x10u){fail(10);return;}
        }
        resuming=false;
        state.phase=LN_N58_PANEL_READY;return;
    }
    if(state.phase!=LN_N58_PANEL_WRITING)return;
#if defined(LINNET_IMAGE_OS) && defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE)
    if(pixel_budget>2048u)pixel_budget=2048u;
#else
    if(pixel_budget>512u)pixel_budget=512u;
#endif
    uint32_t remaining=pixel_count-state.pixels_completed;
    if(pixel_budget>remaining)pixel_budget=remaining;
    uint32_t began=ln_s5l8720_time_us();
    uint16_t packed[512];
    while(pixel_budget){
        if(ln_s5l8720_time_us()-began>=1000u)break;
        uint32_t count=pixel_budget>512u?512u:pixel_budget,written;
        uint32_t offset=state.pixels_completed;
        const uint16_t *pixels=source+offset;
        if(source_stride!=source_width){
            /* Recompute from the exact completed prefix after every chunk.
             * Packing shares the turn's deadline and never enlarges the stack. */
            uint32_t column=offset%source_width,row=offset/source_width,at=0;
            while(at<count){
                uint32_t take=source_width-column;
                if(take>count-at)take=count-at;
                const uint16_t *span=source+row*source_stride+column;
                for(uint32_t n=0;n<take;n++)packed[at+n]=span[n];
                at+=take;column=0;row++;
            }
            pixels=packed;
        }
        if(ln_s5l8720_time_us()-began>=1000u)break;
        bool ok=ln_s5l8720_lcd_write_timed(pixels,count,&written,began);
        state.pixels_completed+=written;pixel_budget-=written;
        if(!ok){fail(7);return;}
        if(written<count)break;
    }
    if(state.pixels_completed==pixel_count){
        if(!ln_s5l8720_lcd_pixels_end()){fail(7);return;}
        source=0;state.frames_completed++;state.phase=LN_N58_PANEL_READY;
    }
}
bool ln_n58_panel_submit_strided(uint16_t x,uint16_t y,uint16_t width,uint16_t height,
    const uint16_t *pixels,uint16_t stride){
    if(state.phase!=LN_N58_PANEL_READY||!pixels||!width||!height||x>=240u||y>=320u||
       width>240u-x||height>320u-y||stride<width||stride>240u||
       ((uintptr_t)pixels&1u)||(uintptr_t)pixels>UINTPTR_MAX-
           ((uint32_t)(height-1u)*stride+width)*sizeof(*pixels))return false;
    uint16_t right=x+width-1,bottom=y+height-1;
    uint8_t columns[]={(uint8_t)(x>>8),(uint8_t)x,(uint8_t)(right>>8),(uint8_t)right};
    uint8_t rows[]={(uint8_t)(y>>8),(uint8_t)y,(uint8_t)(bottom>>8),(uint8_t)bottom};
    if(!ln_s5l8720_lcd_command(0x2a,columns,4)||!ln_s5l8720_lcd_command(0x2b,rows,4)||
       !ln_s5l8720_lcd_command(0x2c,0,0)||!ln_s5l8720_lcd_pixels_begin()){fail(5);return false;}
    source=pixels;source_width=width;source_stride=stride;
    pixel_count=(uint32_t)width*height;state.pixels_completed=0;
    state.phase=LN_N58_PANEL_WRITING;return true;
}
bool ln_n58_panel_submit(uint16_t x,uint16_t y,uint16_t width,uint16_t height,const uint16_t *pixels){
    return ln_n58_panel_submit_strided(x,y,width,height,pixels,width);
}
bool ln_n58_panel_show(void){
    if(state.phase!=LN_N58_PANEL_READY)return false;
    uint8_t power;
    if(!ln_s5l8720_lcd_command(0x29,0,0)||!ln_s5l8720_lcd_read(0x0a,&power,1)){fail(5);return false;}
    if((power&0x14u)!=0x14u){fail(8);return false;}
    state.display_on=1;return true;
}
bool ln_n58_panel_sleep(void){
    if(state.phase!=LN_N58_PANEL_READY)return false;
    if(!ln_s5l8720_lcd_command(0x28,0,0)||!ln_s5l8720_lcd_command(0x10,0,0)){
        fail(10);return false;
    }
    state.display_on=0;
    power_deadline=ln_s5l8720_time_us()+LN_N58_PANEL_SETTLE_US;
    state.phase=LN_N58_PANEL_SLEEPING;return true;
}
bool ln_n58_panel_resume(void){
    if(state.phase==LN_N58_PANEL_SLEEPING||state.phase==LN_N58_PANEL_ASLEEP){
        resume_requested=true;return true;
    }
    return state.phase==LN_N58_PANEL_WAKING||state.phase==LN_N58_PANEL_READY;
}
static bool restore_standby_panel(void){
    bool awake=(state.power&0x10u)!=0;
    if(awake&&!ln_n58_panel_resume())return false;
    uint32_t start=ln_s5l8720_time_us();
    while(state.phase==LN_N58_PANEL_SLEEPING||state.phase==LN_N58_PANEL_WAKING||
          (awake&&state.phase==LN_N58_PANEL_ASLEEP)){
        ln_n58_panel_poll(0);
        if(ln_s5l8720_time_us()-start>=2u*LN_N58_PANEL_SETTLE_US+10000u||
           !ln_s5l8720_delay_us(1000u))return false;
    }
    return state.phase!=LN_N58_PANEL_FAILED;
}
bool ln_n58_panel_close(void){
    if(!ln_n58_panel_active()){state.phase=LN_N58_PANEL_CLOSED;source=0;return true;}
    bool ok=true;
    if(state.phase==LN_N58_PANEL_WRITING||state.phase==LN_N58_PANEL_FAILED)
        ok=ln_s5l8720_lcd_pixels_end();
    /* Restore the observed panel sleep/display state before releasing pins. */
    if(state.phase==LN_N58_PANEL_SLEEPING||state.phase==LN_N58_PANEL_ASLEEP||resuming){
        if(!(state.power&0x10u))resume_requested=false;
        ok=restore_standby_panel()&&ok;
    }
    if(state.phase!=LN_N58_PANEL_ASLEEP){
        if((state.power&4u)&&!state.display_on&&state.phase==LN_N58_PANEL_READY)
            ok=ln_n58_panel_show()&&ok;
        if(!(state.power&4u))ok=ln_s5l8720_lcd_command(0x28,0,0)&&ok;
        if(!(state.power&0x10u))ok=ln_s5l8720_lcd_command(0x10,0,0)&&ok;
    }
    bool closed=ln_s5l8720_lcd_close();
    if(closed){state.phase=LN_N58_PANEL_CLOSED;source=0;}
    if(!ok||!closed){state.error=9;return false;}
    return true;
}
void ln_n58_panel_snapshot(struct ln_n58_panel_status *out){if(out)*out=state;}
