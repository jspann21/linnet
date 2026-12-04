/* CPU-owned N58 RGB565 presentation. The draw buffer remains available while
 * one immutable frame drains through the native bounded panel service. No COP,
 * ARM926 cache alias, host rendering, or borrowed monitor worker is involved.
 * Full OS integration and cold-panel startup remain separate admission gates. */
#include "hal/api/display.h"
#include "hal/arm1176/state.h"
#include "hal/s5l8720/timer.h"
#include "targets/nano4g-n58s/lcd.h"
#include "boot/include/linnet_boot.h"
#include "linnet_build.h"
#include "display_status.h"
#if defined(LINNET_IMAGE_OS) && defined(LINNET_N58_BRINGUP)
#include "input.h"
#include "targets/nano4g-n58s/orientation_frame.h"
#define N58_ROTATION 1
#else
#define N58_ROTATION 0
#endif
_Static_assert(LINNET_UI_WIDTH==240&&LINNET_UI_HEIGHT==320,"N58 portrait canvas required");
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
/* Both buffers have one CPU owner. LCD scanout is PIO and USB capture copies
 * through its own DMA reservation, so these belong in the cached player pool. */
#define N58_FRAME_MEMORY __attribute__((section(".player_framebuffer"),aligned(32)))
#else
#define N58_FRAME_MEMORY __attribute__((section(".dram.display"),aligned(32)))
#endif
static uint16_t draw[LINNET_DISPLAY_PIXELS] N58_FRAME_MEMORY;
static uint16_t frame[LINNET_DISPLAY_PIXELS] N58_FRAME_MEMORY;
static struct ln_display_metrics metrics;
/* Cumulative CPU/service intervals, modulo2^32. No per-pixel instrumentation. */
static uint32_t display_time[14];
static void display_time_max(unsigned field,uint32_t value){if(value>display_time[field])display_time[field]=value;}
void ln_n58_display_paint_time(uint32_t elapsed){display_time[11]+=elapsed;display_time[12]++;display_time_max(13,elapsed);}
void ln_n58_display_timing(uint32_t out[14]){if(out)for(unsigned n=0;n<14;n++)out[n]=display_time[n];}
static bool initialized,healthy,dirty,pending;
static bool snapshot_presented;
static bool standby_requested,panel_in_standby;
static uint32_t init_error,started,snapshot_crc32,last_service,last_pixel_progress,max_service_gap,frame_services;
static uint32_t canvas_pose,queued_pose,applied_pose,rotations_completed;
static unsigned requested_pose(void){
#if N58_ROTATION
    struct ln_n58_orientation_state state;ln_n58_input_orientation_snapshot(&state);
    return state.current<=LN_N58_WHEEL_RIGHT?state.current:LN_N58_UPRIGHT;
#else
    return 0;
#endif
}
void ln_n58_display_diagnostics(uint32_t words[14]){
    struct ln_n58_panel_status panel;ln_n58_panel_snapshot(&panel);
    uint32_t now=ln_s5l8720_time_us();
    const uint32_t values[]={pending,healthy,pending?now-started:0,started,now,
        max_service_gap,frame_services,metrics.pairs_written,metrics.frames_completed,
        metrics.last_error,panel.pixels_completed,panel.phase,panel.error,snapshot_crc32};
    for(unsigned n=0;n<14;n++)words[n]=values[n];
}
static void retain_failure(void){
#ifdef LINNET_N58_BRINGUP
    /* Reserved CPU-only mailbox slot, surviving the verified SRAM return.
     * No media, unit identity or flash write belongs to this diagnostic. */
    uint8_t wire[128]={0};uint32_t words[14];ln_n58_display_diagnostics(words);
    static const uint8_t magic[8]={'L','N','N','4','D','S','P','1'};
    static const uint8_t build[32]=LINNET_BUILD_ID_BYTES;
    for(unsigned n=0;n<8;n++)wire[n]=magic[n];
    for(unsigned n=0;n<32;n++)wire[8+n]=build[n];
    for(unsigned n=0;n<14;n++)for(unsigned b=0;b<4;b++)wire[40+4*n+b]=(uint8_t)(words[n]>>(8*b));
    uint32_t crc=ln_crc32(wire,124);
    for(unsigned b=0;b<4;b++)wire[124+b]=(uint8_t)(crc>>(8*b));
    volatile uint8_t *out=(volatile uint8_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x200u);
    for(unsigned n=0;n<8;n++)out[n]=0;
    for(unsigned n=8;n<128;n++)out[n]=wire[n];
    ln_arm1176_barrier();for(unsigned n=0;n<8;n++)out[n]=wire[n];ln_arm1176_barrier();
#endif
}
static bool fail(uint32_t error){
    healthy=false;metrics.last_error=error;metrics.failures++;retain_failure();
    pending=false;metrics.queued_jobs=0;return false;
}
static bool open_panel(void){
    if(!ln_arm1176_runtime_ready()||!ln_n58_panel_begin()){init_error=1;return false;}
    uint32_t began=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<1000000u;budget++){
        ln_n58_panel_poll(0);
        struct ln_n58_panel_status state;ln_n58_panel_snapshot(&state);
        if(state.phase==LN_N58_PANEL_READY){initialized=healthy=true;init_error=0;return true;}
        if(state.phase==LN_N58_PANEL_FAILED){init_error=0x100u|state.error;break;}
        if(ln_s5l8720_time_us()-began>=150000u){init_error=2;break;}
    }
    if(!init_error)init_error=2;
    (void)ln_n58_panel_close();return false;
}
bool ln_display_init(void){
    if(initialized||ln_n58_panel_active())return false;
    metrics=(struct ln_display_metrics){.generation=1};
    for(unsigned n=0;n<14;n++)display_time[n]=0;
    pending=standby_requested=panel_in_standby=snapshot_presented=false;healthy=false;dirty=true;init_error=0;
    canvas_pose=queued_pose=applied_pose=rotations_completed=0;
    started=last_service=max_service_gap=frame_services=0;
    for(uint32_t n=0;n<LINNET_DISPLAY_PIXELS;n++)draw[n]=frame[n]=0;
    snapshot_crc32=ln_crc32((const uint8_t *)frame,LINNET_DISPLAY_BYTES);
    return open_panel();
}
uint32_t ln_display_init_error(void){return init_error;}
bool ln_n58_display_viewport(uint32_t *width,uint32_t *height,uint32_t *revision){
    if(!width||!height||!revision||!initialized||!healthy)return false;
    unsigned pose=requested_pose();
    *width=(pose&1u)?320u:240u;*height=(pose&1u)?240u:320u;*revision=pose;
    return true;
}
bool ln_n58_display_canvas_commit(uint32_t revision){
    if(!initialized||!healthy||pending||revision>3u)return false;
    canvas_pose=revision;return true;
}
uint16_t *ln_display_framebuffer(void){return initialized&&healthy?draw:0;}
/* Direct-frame transactions are optional. Ordinary rendering uses draw[]. */
uint16_t *ln_display_direct_framebuffer(void){return 0;}
bool ln_display_damage(int32_t x,int32_t y,int32_t width,int32_t height){
    if(!initialized||!healthy||width<=0||height<=0||
       x>=(int32_t)((canvas_pose&1u)?320u:240u)||y>=(int32_t)((canvas_pose&1u)?240u:320u)||
       (int64_t)x+width<=0||(int64_t)y+height<=0)return false;
    dirty=true;return true;
}
void ln_n58_display_standby(bool enabled){standby_requested=enabled;}
bool ln_n58_display_ready(bool visible){
    if(!initialized||!healthy||standby_requested||panel_in_standby)return false;
    if(!visible)return true;
    struct ln_n58_panel_status panel;ln_n58_panel_snapshot(&panel);
    return panel.display_on!=0;
}
bool ln_display_present(void){
    if(!ln_n58_display_ready(false)||pending||!dirty)return false;
    queued_pose=canvas_pose;
    uint16_t x=0,y=0,width=240,height=320;
    uint32_t copy_started=ln_s5l8720_time_us();
#if N58_ROTATION
    struct ln_n58_frame_damage damage;
    if(!ln_n58_orientation_frame_damage(draw,frame,queued_pose,&damage))return fail(6);
    if(snapshot_presented&&damage.width&&damage.height){
        x=damage.x;y=damage.y;width=damage.width;height=damage.height;
    }
#else
    for(uint32_t n=0;n<LINNET_DISPLAY_PIXELS;n++)frame[n]=draw[n];
#endif
    uint32_t copy_us=ln_s5l8720_time_us()-copy_started;display_time[0]+=copy_us;display_time[1]++;display_time_max(2,copy_us);
    /* The immutable queued snapshot changes only here. Hash it before opening
     * the timed panel transaction; read-only USB observations must not hash
     *153600 bytes inside SETUP while foreground scanout waits for service. */
    uint32_t crc_started=ln_s5l8720_time_us();
    snapshot_crc32=ln_crc32((const uint8_t *)frame,LINNET_DISPLAY_BYTES);
    uint32_t crc_us=ln_s5l8720_time_us()-crc_started;display_time[3]+=crc_us;display_time[4]++;display_time_max(5,crc_us);
    if(!ln_arm1176_runtime_ready()||!ln_n58_panel_submit_strided(x,y,width,height,frame+y*240u+x,240))return fail(1);
    dirty=false;pending=true;started=ln_s5l8720_time_us();
    last_service=last_pixel_progress=started;max_service_gap=frame_services=0;
    metrics.frames_submitted++;metrics.head++;metrics.queued_jobs=1;
    metrics.queue_high_water=1;return true;
}
bool ln_display_service(uint32_t max_pairs){
    if(!initialized||!healthy)return false;
    if(!pending){
        if(standby_requested&&!panel_in_standby){
            if(!ln_n58_panel_sleep())return fail(7);
            panel_in_standby=true;snapshot_presented=false;
        }
        if(panel_in_standby){
            if(!standby_requested&&!ln_n58_panel_resume())return fail(8);
            ln_n58_panel_poll(0);
            struct ln_n58_panel_status panel;ln_n58_panel_snapshot(&panel);
            if(panel.phase==LN_N58_PANEL_FAILED)return fail(0x100u|panel.error);
            if(panel.phase==LN_N58_PANEL_READY)panel_in_standby=false;
        }
        return true;
    }
    uint32_t now=ln_s5l8720_time_us(),gap=now-last_service;last_service=now;frame_services++;
    if(gap>max_service_gap)max_service_gap=gap;
#if defined(LINNET_IMAGE_OS) && defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE)
    if(max_pairs>1024u)max_pairs=1024u;
#else
    if(max_pairs>256u)max_pairs=256u;
#endif
    struct ln_n58_panel_status before,after;
    uint32_t service_started=ln_s5l8720_time_us();
    ln_n58_panel_snapshot(&before);ln_n58_panel_poll(max_pairs*2u);ln_n58_panel_snapshot(&after);
    uint32_t service_us=ln_s5l8720_time_us()-service_started;display_time[6]+=service_us;display_time[7]++;display_time_max(8,service_us);
    if(after.pixels_completed>before.pixels_completed)last_pixel_progress=ln_s5l8720_time_us();
    if(after.pixels_completed>=before.pixels_completed)
        metrics.pairs_written+=(after.pixels_completed+1u)/2u-(before.pixels_completed+1u)/2u;
    if(after.phase==LN_N58_PANEL_FAILED)return fail(0x100u|after.error);
    if(after.phase==LN_N58_PANEL_READY){
        if(!standby_requested&&!after.display_on&&!ln_n58_panel_show())return fail(2);
        uint32_t elapsed=ln_s5l8720_time_us()-started;
        if(elapsed>metrics.max_present_us)metrics.max_present_us=elapsed;
        display_time[9]+=elapsed;display_time[10]++;
        if(applied_pose!=queued_pose){applied_pose=queued_pose;rotations_completed++;}
        pending=false;snapshot_presented=true;metrics.frames_completed++;metrics.jobs_completed++;
        metrics.tail++;metrics.queued_jobs=0;return true;
    }
    /* A progressing scanout can span a slow media read. The panel I/O driver
     * bounds each transaction; this deadline detects a lack of pixel progress. */
    if(ln_s5l8720_time_us()-last_pixel_progress>=400000u)return fail(3);
    return true;
}
bool ln_display_busy(void){return pending;}
bool ln_display_quiesce(void){
    bool closed=ln_n58_panel_close();
    if(!closed)return fail(4);
    if(pending)metrics.generation++;
    pending=standby_requested=panel_in_standby=snapshot_presented=false;initialized=false;healthy=false;dirty=true;
    metrics.queued_jobs=0;return true;
}
bool ln_display_reset(void){
    if(!ln_display_quiesce())return false;
    metrics.generation++;metrics.resets++;metrics.last_error=0;
    return open_panel();
}
void ln_display_presentation_snapshot(struct ln_display_presentation *out){
    if(out)*out=(struct ln_display_presentation){metrics.frames_submitted,
        metrics.frames_completed,metrics.failures,metrics.resets,metrics.generation};
}
void ln_display_get_metrics(struct ln_display_metrics *out){if(out)*out=metrics;}
const uint16_t *ln_display_snapshot(void){return initialized?frame:0;}
uint32_t ln_display_snapshot_crc32(void){
    return initialized?snapshot_crc32:0;
}
size_t ln_display_capture(uint8_t *out,size_t capacity){
    if(!initialized||!out||capacity<LINNET_DISPLAY_BYTES)return 0;
    for(uint32_t n=0;n<LINNET_DISPLAY_PIXELS;n++){
        out[2*n]=(uint8_t)frame[n];out[2*n+1]=(uint8_t)(frame[n]>>8);
    }
    return LINNET_DISPLAY_BYTES;
}
/* N58 selects row scanout without a COP or frame-pulse IRQ. These optional
 * capabilities report their absence; no existing worker is patched. */
bool ln_display_cop_capable(void){return false;}
bool ln_display_upgrade_monitor(void){return false;}
bool ln_display_upgrade_blit(void){return false;}
uint32_t ln_display_cop_error(void){return 1;}
void ln_display_column_mode(bool enabled){if(enabled)metrics.last_error=5;}
void ln_display_sync_irq(void){}
void ln_display_cop_diagnostics(uint32_t out[8]){
    if(out)for(unsigned n=0;n<8;n++)out[n]=n==0?1:0;
}
uint32_t ln_display_target_diagnostics(uint32_t selector,uint32_t out[32]){
    if(!out)return 0;
    if(selector==10){
        uint32_t locked=0,face=0;
#if N58_ROTATION
        struct ln_n58_orientation_state state;ln_n58_input_orientation_snapshot(&state);
        locked=state.locked;face=state.face;
#endif
        const uint32_t v[]={requested_pose(),queued_pose,applied_pose,rotations_completed,locked,face,
            0,0,240,320,(applied_pose&1u)?320u:240u,(applied_pose&1u)?240u:320u,pending,healthy};
        for(unsigned n=0;n<14;n++)out[n]=v[n];return 14;
    }
    if(selector!=9)return 0;
    struct ln_n58_panel_status state;ln_n58_panel_snapshot(&state);
    out[0]=0x344e434cu;out[1]=state.phase;out[2]=state.error;
    out[3]=state.pixels_completed;out[4]=state.frames_completed;
    out[5]=(uint32_t)state.identity[1]|((uint32_t)state.identity[2]<<8);
    return 6;
}
#if !defined(LINNET_PROFILE_RELEASE)
void ln_display_sync_diagnostics(uint32_t out[16]){
    if(!out)return;
    for(unsigned n=0;n<16;n++)out[n]=0;
    out[0]=0x4e595344u;out[7]=pending;out[8]=metrics.frames_submitted;
    out[9]=metrics.frames_completed;out[10]=metrics.failures;
    out[11]=metrics.pairs_written;out[12]=metrics.max_present_us;
}
void ln_display_blit_diagnostics(uint32_t out[16]){
    if(!out)return;
    for(unsigned n=0;n<16;n++)out[n]=0;
    out[0]=0x344e4c42u;out[1]=healthy;out[2]=dirty;out[3]=pending;
}
uint32_t ln_display_column_mismatches(void){return UINT32_MAX;}
int ln_recovery_presentation_stop(void){return ln_display_quiesce()?1:0;}
#endif
