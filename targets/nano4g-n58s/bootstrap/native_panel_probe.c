/* RAM-only native driver exercise. The panel state machine and FIFO driver
 * are the same sources used by the OS target, not a second host-paced path. */
#include "targets/nano4g-n58s/lcd.h"
#include "boot/include/linnet_bytes.h"
#include "hal/s5l8720/lcd_bus.h"
#ifdef LINNET_N58_NATIVE_DISPLAY
#include "hal/api/display.h"
#include "hal/s5l8720/timer.h"
static bool presentation;
static uint32_t presentation_started,presentation_elapsed;
#endif
#ifdef LINNET_N58_NATIVE_BOOT_SCREENS
#include "monitor_build.h"
extern bool ln_lcd_boot(void);
extern bool ln_lcd_boot_menu(uint32_t available,uint32_t selected,bool starting);
extern bool ln_lcd_fault(uint32_t reason,const uint8_t build[32]);
#endif
static uint16_t line[240];
static bool drawing;
static uint32_t rows,action_status;
void ln_n58_native_panel_poll(void){
#ifdef LINNET_N58_NATIVE_DISPLAY
    if(presentation){
        if(drawing){
            if(!ln_display_service(256)){drawing=false;action_status=68;}
            else if(!ln_display_busy()){
                drawing=false;rows=320;
                presentation_elapsed=ln_s5l8720_time_us()-presentation_started;
            }
        }
        return;
    }
#endif
    ln_n58_panel_poll(512);
    if(!drawing)return;
    struct ln_n58_panel_status state;ln_n58_panel_snapshot(&state);
    if(state.phase==LN_N58_PANEL_FAILED){drawing=false;return;}
    if(state.phase!=LN_N58_PANEL_READY)return;
    if(rows==320u){action_status=ln_n58_panel_show()?1:65;drawing=false;return;}
    static const uint16_t colors[]={0xffff,0xffe0,0x07ff,0x07e0,0xf81f,0xf800,0x001f,0};
    unsigned stripe=0,next=30;
    for(unsigned x=0;x<240;x++){
        if(x==next){stripe++;next+=30;}
        line[x]=(!x||x==239||!rows||rows==319)?0xffff:colors[stripe];
    }
    if(ln_n58_panel_submit(0,(uint16_t)rows,240,1,line))rows++;
    else{action_status=66;drawing=false;}
}
void ln_n58_native_panel_probe(unsigned action,uint8_t out[64]){
#ifdef LINNET_N58_NATIVE_BOOT_SCREENS
    if(action>=7&&action<=9){
        static const uint8_t build[32]=LINNET_N58_MONITOR_BUILD;
        uint32_t began=ln_s5l8720_time_us();
        bool ok=action==7?ln_lcd_boot():action==8?ln_lcd_fault(0x4e580001u,build):
                ln_lcd_boot_menu(5,1,false);
        presentation=true;drawing=false;rows=ok?320:0;action_status=ok?1:72;
        presentation_elapsed=ln_s5l8720_time_us()-began;goto snapshot;
    }
#endif
#ifdef LINNET_N58_NATIVE_DISPLAY
    if(action==6){
        for(unsigned n=0;n<64;n++)out[n]=0;
        static const uint8_t magic[]={'L','N','N','4','F','R','M','1'};
        for(unsigned n=0;n<8;n++)out[n]=magic[n];
        struct ln_display_metrics m;ln_display_get_metrics(&m);
        const uint32_t words[]={action_status,m.frames_submitted,m.frames_completed,
            m.failures,m.last_error,m.pairs_written,m.max_present_us,m.generation,
            m.queued_jobs,presentation_elapsed,presentation,drawing,
            ln_display_snapshot_crc32(),ln_display_init_error()};
        for(unsigned n=0;n<14;n++)ln_write_le32(out+8+n*4,words[n]);
        return;
    }
    if(action==5){
        if(ln_n58_panel_active()||presentation){action_status=64;goto snapshot;}
        rows=0;drawing=false;presentation_elapsed=0;
        if(!ln_display_init()){action_status=69;goto snapshot;}
        presentation=true;
        uint16_t *pixels=ln_display_framebuffer();
        static const uint16_t colors[]={0xffff,0xffe0,0x07ff,0x07e0,0xf81f,0xf800,0x001f,0};
        if(!pixels){action_status=70;goto snapshot;}
        for(unsigned y=0;y<320;y++){
            unsigned stripe=0,next=30;
            for(unsigned x=0;x<240;x++){
                if(x==next){stripe++;next+=30;}
                *pixels++=(!x||x==239||!y||y==319)?0xffff:colors[stripe];
            }
        }
        presentation_started=ln_s5l8720_time_us();
        drawing=ln_display_present();action_status=drawing?1:71;
        goto snapshot;
    }
#endif
    if(action==4){
        for(unsigned n=0;n<64;n++)out[n]=0;
        static const uint8_t magic[]={'L','N','N','4','B','U','S','1'};
        for(unsigned n=0;n<8;n++)out[n]=magic[n];
        uint32_t context[8];ln_s5l8720_lcd_read_context(context);
        for(unsigned n=0;n<8;n++)ln_write_le32(out+8+n*4,context[n]);
        return;
    }
    if(action==1){rows=0;drawing=false;action_status=ln_n58_panel_begin()?1:64;}
    if(action==2){
#ifdef LINNET_N58_NATIVE_DISPLAY
        if(presentation){action_status=64;goto snapshot;}
#endif
        struct ln_n58_panel_status state;ln_n58_panel_snapshot(&state);
        if(!drawing&&state.phase==LN_N58_PANEL_READY){rows=0;drawing=true;action_status=1;}
        else action_status=64;
    }
    if(action==3){
        drawing=false;
#ifdef LINNET_N58_NATIVE_DISPLAY
        if(presentation){
            action_status=ln_display_quiesce()?1:67;
            if(action_status==1)presentation=false;
        }else
#endif
        action_status=ln_n58_panel_close()?1:67;
    }
#ifdef LINNET_N58_NATIVE_DISPLAY
snapshot:;
#endif
    struct ln_n58_panel_status state;ln_n58_panel_snapshot(&state);
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','P','N','L','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    ln_write_le32(out+8,action_status);ln_write_le32(out+12,state.phase);
    ln_write_le32(out+16,state.error);ln_write_le32(out+20,state.pixels_completed);
    ln_write_le32(out+24,state.frames_completed);ln_write_le32(out+28,rows);
    for(unsigned n=0;n<4;n++)out[32+n]=state.identity[n];
    out[36]=state.power;out[37]=state.pixel_format;out[38]=state.display_on;
    ln_write_le32(out+40,ln_n58_panel_active());ln_write_le32(out+44,drawing);
    uint32_t trace[4];ln_s5l8720_lcd_read_trace(trace);
    for(unsigned n=0;n<4;n++)ln_write_le32(out+48+n*4,trace[n]);
}
