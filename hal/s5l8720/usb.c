/* Native DWC device owner. EP0 mechanics derive from Linnet's qualified N58
 * bootstrap transport. Explicit Link candidates add the shared protocol's
 * RAM loader and normal controls; this owner grants no raw flash commands. */
#include "os_usb.h"
#include "startup_trace.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#define STARTUP_TRACE(stage,detail) ln_n58_startup_trace(stage,detail,0,0)
#else
#define STARTUP_TRACE(stage,detail) ((void)0)
#endif
#ifdef LINNET_N58_LINK_CANDIDATE
#include "link.h"
static uint32_t link_in_bytes;
static bool link_in_active,link_in_complete;
#endif
#ifdef LINNET_N58_ROOT_PREPARE_CANDIDATE
#include "root_prepare.h"
#endif
#ifdef LINNET_N58_RECOVERY_CANDIDATE
#include "recovery.h"
#endif
#include "hal/arm1176/state.h"
#include "hal/arm1176/mmu.h"
#include "memory_layout.h"
#include "mmu_map.h"
#include "hal/api/platform.h"
#include "hal/api/core.h"
#include "hal/api/input.h"
#include "hal/api/display.h"
#include "kernel/runtime.h"
#include "services/storage/storage.h"
#include "linnet_build.h"
#include "timer.h"
#include "nand_read.h"
#include "storage_schedule.h"
#include "wheel.h"
#include "input.h"
#include "boot/include/linnet_boot.h"
#include "hal/api/ata.h"
#include "hal/api/power.h"
#include "targets/nano4g-n58s/motion.h"
#include "targets/nano4g-n58s/board.h"
#include "targets/nano4g-n58s/rtc.h"
#include "targets/nano4g-n58s/pmu.h"
#include "targets/nano4g-n58s/battery.h"
#ifdef LINNET_N58_AUDIO_CANDIDATE
#include "audio_control.h"
#include "pcm_dma.h"
#endif
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define USB(o) REG(0x38400000u+(o))
#define IN(o) USB(0x900u+(o))
#define OUT(o) USB(0xb00u+(o))
#define ENABLE (1u<<31)
#define CNAK (1u<<26)
#define SNAK (1u<<27)
#define STALL (1u<<21)
#define ACTIVE (1u<<15)
/* DMA buffers have their own physical reservation. They cannot become
 * cacheable accidentally when resident CPU data gains an MMU policy. */
static uint8_t setup_bytes[64] __attribute__((section(".dram.usb"),aligned(32)));
static uint8_t response[64] __attribute__((section(".dram.usb"),aligned(32)));
#if defined(LINNET_IMAGE_OS) && defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_VIDEO)
/* CPU-only frozen readout; EP0 copies each bounded page through response[]. */
static uint8_t video_timing[128];
static bool video_timing_valid;
#endif
static bool initialized,failure,return_pending,fault_mode;
static uint32_t configured,generation,stop_proof;
#ifdef LINNET_N58_BRINGUP
static const uint8_t build_id[32]=LINNET_BUILD_ID_BYTES;
extern const uint8_t ln_start[],__code_end[],__image_end[],__bss_start[],__bss_end[];
extern const uint8_t __stack_top[],__irq_stack[],__fiq_stack[];
#endif
/* Retain the installed Apple driver. Standard DFU download is stalled; the
 * Link candidate has a distinct native revision for safe host discovery. */
static const uint8_t device[]={18,1,0,2,0,0,0,64,0xac,5,0x25,0x12,
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
    4,
#elif defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE)
    3,
#elif defined(LINNET_N58_LINK_CANDIDATE)
    2,
#else
    1,
#endif
    0x13,1,2,0,1};
static const uint8_t config[]={9,2,27,0,1,1,0,0x80,50,
    9,4,0,0,0,0xfe,1,2,0,9,0x21,2,0,0,0,8,0x10,1};
static const uint8_t language[]={4,3,9,4};
static const uint8_t manufacturer[]={14,3,'L',0,'i',0,'n',0,'n',0,'e',0,'t',0};
static const uint8_t product[]={30,3,'L',0,'i',0,'n',0,'n',0,'e',0,'t',0,' ',0,'N',0,'a',0,'n',0,'o',0,' ',0,'O',0,'S',0};
static uint16_t u16(const uint8_t *p){return (uint16_t)(p[0]|((uint16_t)p[1]<<8));}
static void put(uint8_t *p,uint32_t v){for(unsigned n=0;n<4;n++)p[n]=(uint8_t)(v>>(8*n));}
static bool wait(volatile uint32_t *reg,uint32_t mask,uint32_t value){
    uint32_t started=ln_s5l8720_time_us();
    for(unsigned budget=0;budget<2000000u;budget++){
        if((*reg&mask)==value)return true;
        if(ln_s5l8720_time_us()-started>=20000u)break;
    }
    failure=true;return false;
}
bool ln_n58_os_usb_stop(void){
    stop_proof=0;
    if(!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init()||
       (REG(0x3c500048u)&4u)||(REG(0x3c50004cu)&8u))return false;
    USB(0x804)|=2;USB(0x18)=0;ln_arm1176_barrier();stop_proof|=1;
    if(!wait(&USB(0x10),1u<<31,1u<<31))return false;
    USB(0x10)=1;
    if(!wait(&USB(0x10),1,0)||!wait(&USB(0x10),1u<<31,1u<<31))return false;
    stop_proof|=6;
    USB(8)&=~0x21u;ln_arm1176_barrier();
    if((USB(8)&0x21u)||(IN(0)&ENABLE)||(OUT(0)&ENABLE))return false;
    stop_proof|=8;
    if(!ln_s5l8720_delay_us(1000))return false;
    stop_proof|=32;initialized=false;configured=0;return stop_proof==0x2f;
}
uint32_t ln_n58_os_usb_stop_proof(void){return stop_proof;}
static void receive(void){
    OUT(0x14)=(uint32_t)(uintptr_t)setup_bytes;OUT(0x10)=(1u<<29)|(1u<<19)|64u;
    ln_arm1176_barrier();OUT(0)|=ENABLE|CNAK;
}
static void reply(const uint8_t *data,uint16_t size,uint16_t requested){
    if(size>requested)size=requested;
    if(data!=response)for(unsigned n=0;n<size;n++)response[n]=data[n];
    receive();IN(0x14)=(uint32_t)(uintptr_t)response;IN(0x10)=(1u<<19)|size;
    ln_arm1176_barrier();IN(0)|=ENABLE|CNAK;
}
static void bus_reset(void){
#ifdef LINNET_N58_LINK_CANDIDATE
    link_in_bytes=0;link_in_active=link_in_complete=false;
    ln_n58_link_reset();
#endif
    configured=0;return_pending=false;generation++;
    USB(0x800)&=~0x7f0u;IN(8)=OUT(8)=UINT32_MAX;
    IN(0)=OUT(0)=ACTIVE|SNAK;receive();
}
static void setup(void){
    uint8_t type=setup_bytes[0],request=setup_bytes[1];
    uint16_t value=u16(setup_bytes+2),index=u16(setup_bytes+4),size=u16(setup_bytes+6);
    if(IN(0)&ENABLE){
        IN(0)|=SNAK;if(!wait(&IN(0),1u<<17,1u<<17))return;
        IN(0)|=1u<<30;if(!wait(&IN(0),ENABLE,0))return;
        USB(0x10)=1u<<5;if(!wait(&USB(0x10),1u<<5,0))return;
    }
    IN(0)&=~STALL;OUT(0)&=~STALL;
    for(unsigned n=0;n<64;n++)response[n]=0;
    if(fault_mode&&type==0x40)goto stall;
#ifdef LINNET_N58_LINK_CANDIDATE
    /* The existing monitor's SETUP-word upload is reliable on both signed
     * Apple drivers. Keep the standard Link stream above that transport; do
     * not expose the unqualified EP0 OUT-data DMA path. */
    link_in_active=link_in_complete=false;link_in_bytes=0;
    if(type==0x40&&request>=0xe4&&request<=0xe7&&!size){
        uint8_t bytes[4]={(uint8_t)value,(uint8_t)(value>>8),(uint8_t)index,(uint8_t)(index>>8)};
        if(!ln_n58_link_receive(bytes,request-0xe3u))goto stall;
        reply(0,0,0);return;
    }
    if(value==0x4c4e&&!index){
        if(type==0x40&&request==0xe0&&!size){
            ln_n58_link_reset();reply(0,0,0);return;
        }
        if(type==0xc0&&request==0xe2&&size==64){
            link_in_bytes=ln_n58_link_read(response+2,62);
            response[0]=(uint8_t)link_in_bytes;
            link_in_active=true;reply(response,64,size);return;
        }
    }
#endif
    if(type==0x80&&request==6){
        if(value==0x100){reply(device,sizeof device,size);return;}
        if(value==0x200){reply(config,sizeof config,size);return;}
        if(value==0x300){reply(language,sizeof language,size);return;}
        if(value==0x301){reply(manufacturer,sizeof manufacturer,size);return;}
        if(value==0x302){reply(product,sizeof product,size);return;}
    }else if(type==0&&request==5&&value<128&&!size){
        USB(0x800)=(USB(0x800)&~0x7f0u)|((uint32_t)value<<4);reply(0,0,0);return;
    }else if(type==0&&request==9&&value<=1&&!size){configured=value;reply(0,0,0);return;
    }else if(type==0x80&&request==8&&size==1){response[0]=(uint8_t)configured;reply(response,1,size);return;
    }else if((type==0x80||type==0x81||type==0x82)&&request==0&&size==2){reply(response,2,size);return;
    }else if(type==0x81&&request==10&&size==1){reply(response,1,size);return;
    }else if(type==0x21&&request==11&&!size&&!value&&!index){reply(0,0,0);return;
    }else if(type==0xa1&&request==5&&size==1){response[0]=2;reply(response,1,size);return;
    }else if(type==0xa1&&request==3&&size==6){response[4]=2;reply(response,6,size);return;
#ifdef LINNET_N58_BRINGUP
    }else if(type==0xc0&&request==0xa0&&!value&&!index&&size==64){
#ifdef LINNET_IMAGE_OS
        const uint8_t magic[]={'L','N','N','4','O','S','0','1'};
#else
        const uint8_t magic[]={'L','N','N','4','B','T','0','1'};
#endif
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<32;n++)response[8+n]=build_id[n];
        uint32_t pc,sp;struct ln_arm1176_state cpu;
        __asm__ volatile("mov %0,pc\nmov %1,sp":"=r"(pc),"=r"(sp));
        if(!ln_arm1176_snapshot(&cpu))goto stall;
        put(response+40,pc);put(response+44,sp);put(response+48,cpu.control);
#ifdef LINNET_IMAGE_OS
        put(response+52,ln_runtime_first_frame_ready());
#elif defined(LINNET_N58_RECOVERY_CANDIDATE)
        struct ln_display_metrics m;ln_display_get_metrics(&m);put(response+52,m.frames_completed!=0u);
#endif
        put(response+56,cpu.vectors);put(response+60,(uint32_t)(__code_end-ln_start));
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xc6&&!index&&size&&size<=64&&
             value<4096u&&size<=4096u-value){
        /* Retained diagnostics only: never a general RAM or NAND window.
         * This remains readable after the panic mutation fence is latched. */
        const volatile uint8_t *mailbox=(const volatile uint8_t *)(uintptr_t)LINNET_MAILBOX_ADDRESS;
        for(unsigned n=0;n<size;n++)response[n]=mailbox[value+n];
        reply(response,size,size);return;
#if defined(LINNET_IMAGE_OS) && defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_VIDEO)
    }else if(type==0xc0&&request==0xc8&&!value&&index<2u&&size==64){
        extern void ln_n58_video_flow_timing(uint8_t out[64],uint32_t usb_generation);
        extern void ln_n58_video_turn_timing(uint8_t out[64],uint32_t usb_generation);
        if(index)ln_n58_video_turn_timing(response,generation);
        else ln_n58_video_flow_timing(response,generation);
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xc7&&!value&&index<2u&&size==64){
        extern void ln_n58_video_timing(uint8_t out[128],uint32_t boot);
        if(!index){ln_n58_video_timing(video_timing,generation);video_timing_valid=true;}
        if(!video_timing_valid)goto stall;
        reply(video_timing+64u*index,64,size);return;
#endif
    }else if(type==0xc0&&request==0xa1&&!value&&!index&&size==64){
        struct ln_core_status c;struct ln_input_state i;ln_core_snapshot(&c);ln_input_snapshot(&i);
        const uint32_t v[]={c.clock_hz,c.irq_count,c.unexpected_irq,c.idle_count,c.idle_us,c.irq_max_us,
            c.timer_valid,c.sdram_valid,i.buttons,i.packets,i.invalid_packets,i.wheel_position,i.touched,i.hold};
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&(request==0xa2||request==0xa3)&&size&&size<=64){
        uint32_t offset=(uint32_t)value|((uint32_t)index<<16);
        const uint8_t *data=request==0xa2?(const uint8_t *)ln_display_snapshot():ln_start;
        uint32_t capacity=request==0xa2?240u*320u*2u:(uint32_t)(__code_end-ln_start);
        if(!data||offset>capacity||size>capacity-offset)goto stall;
        reply(data+offset,size,size);return;
    }else if(type==0xc0&&request==0xa4&&!value&&index<=2u&&size==64){
        if(index==2u){
            extern void ln_n58_display_timing(uint32_t words[14]);uint32_t words[14];
            const uint8_t magic[8]={'L','N','N','4','D','S','T','1'};ln_n58_display_timing(words);
            for(unsigned n=0;n<8;n++)response[n]=magic[n];
            for(unsigned n=0;n<14;n++)put(response+8+4*n,words[n]);reply(response,64,size);return;
        }
        if(index){
            extern void ln_n58_display_diagnostics(uint32_t words[14]);
            const uint8_t magic[8]={'L','N','N','4','D','S','P','1'};uint32_t words[14];
            ln_n58_display_diagnostics(words);
            for(unsigned n=0;n<8;n++)response[n]=magic[n];
            for(unsigned n=0;n<14;n++)put(response+8+4*n,words[n]);reply(response,64,size);return;
        }
        struct ln_display_metrics m;ln_display_get_metrics(&m);
        const uint32_t v[]={(uintptr_t)__image_end,(uintptr_t)__bss_start,(uintptr_t)__bss_end,
            (uintptr_t)__stack_top,(uintptr_t)__irq_stack,(uintptr_t)__fiq_stack,
            m.frames_submitted,m.frames_completed,m.failures,m.last_error,
            ln_display_snapshot_crc32(),generation,stop_proof,m.queued_jobs};
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
#if defined(LINNET_IMAGE_OS) && defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE)
    }else if(type==0xc0&&request==0xa6&&!value&&index==3u&&size==64){
        ln_n58_recovery_os_display_read_observe(response,generation);reply(response,64,size);return;
#endif
    }else if(type==0xc0&&request==0xa6&&!value&&index==2u&&size==64){
        extern void ln_n58_volume_read_diagnostics(uint32_t out[14]);
        const uint8_t magic[8]={'L','N','N','4','R','D','M','1'};uint32_t words[14];
        ln_n58_volume_read_diagnostics(words);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,words[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xa6&&!value&&index==1u&&size==64){
        const uint8_t magic[8]={'L','N','N','4','R','D','F','1'};uint32_t words[14];
        ln_n58_storage_failure_snapshot(words);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,words[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xa6&&!value&&!index&&size==64){
        struct ln_ata_info a;struct ln_n58_reader_status r;uint32_t schedule[4];
        ln_ata_snapshot(&a);ln_n58_reader_snapshot(&r);ln_n58_storage_schedule_snapshot(schedule);
        const uint32_t v[]={a.initialized,a.initializing,a.busy,a.failed,(uint32_t)a.sectors,
            a.sectors_read,a.errors,r.phase,r.error,r.volume_phase,schedule[0],schedule[1],schedule[2],schedule[3]};
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xa7&&!value&&!index&&size==64){
        extern void ln_n58_volume_status(uint8_t out[64]);
        ln_n58_volume_status(response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xa8&&!value&&!index&&size==64){
        struct ln_n58_accel_state m;struct ln_power_state p;struct ln_n58_board_state b;
        ln_n58_accel_snapshot(&m);ln_power_snapshot(&p);ln_n58_board_snapshot(&b);
        uint32_t xyz=(uint8_t)m.xyz[0]|((uint32_t)(uint8_t)m.xyz[1]<<8)|((uint32_t)(uint8_t)m.xyz[2]<<16);
        const uint32_t v[]={m.phase,m.error,m.samples,m.discarded,m.timestamp_us,m.span_us,
            xyz,m.valid,p.flags,p.samples,p.backlight_on,p.brightness,b.light_owned,
            (uint32_t)b.current_led[0]|((uint32_t)b.current_led[1]<<8)};
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xa9&&!value&&!index&&size==64){
        uint32_t v[16];ln_input_diagnostics(v);
        for(unsigned n=0;n<16;n++)put(response+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xaa&&!value&&!index&&size==64){
        const uint32_t *saved=(const uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x100u);
        uint32_t actual=0;
        if(saved[0]==0x31524e4cu&&saved[1]==0x22000050u&&saved[2]&&saved[2]<=0xffb0u)
            actual=ln_crc32((const void *)(uintptr_t)saved[1],saved[2]);
        const uint32_t v[]={saved[0],saved[1],saved[2],saved[3],actual,saved[17],saved[18],
            REG(0x38e00010u),REG(0x38e01010u),ln_n58_accel_active(),ln_s5l8720_wheel_active(),
            ln_n58_board_light_active(),ln_n58_os_usb_stop_proof(),saved[31]};
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xab&&!value&&index<2&&size==64){
        uint32_t v[24];ln_storage_state(v);
        for(unsigned n=0;n<16&&n+index*16u<24;n++)put(response+4*n,v[n+index*16u]);
        if(index){
            struct ln_n58_reader_status r;ln_n58_reader_snapshot(&r);
            put(response+32,r.mapped_sectors);put(response+36,r.media_start);put(response+40,r.sectors);
        }
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xad&&!value&&index==4&&size==64){
        const uint8_t magic[]={'L','N','N','4','A','P','P','1'};
        extern void ln_n58_volume_control_append(uint32_t out[14]);
        uint32_t v[14];ln_n58_volume_control_append(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xac&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','M','E','M','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        struct ln_arm1176_state cpu;if(!ln_arm1176_snapshot(&cpu))goto stall;
        put(response+8,cpu.control);put(response+12,cpu.cache_type);
        put(response+16,ln_arm1176_runtime_ready());
        put(response+20,ln_arm1176_physical_entry_ready());
        if(ln_arm1176_mmu_owned()){
            uint32_t m[14];ln_arm1176_mmu_diagnostics(m);
            const uint32_t v[]={2,m[4],m[5],m[6],m[7],m[13],m[3],m[8],m[9],m[1]};
            for(unsigned n=0;n<10;n++)put(response+24+4*n,v[n]);
        }
        reply(response,64,size);return;
#ifdef LINNET_N58_FTL_AUDIT
    }else if(type==0xc0&&request==0xad&&!value&&index<4&&size==64){
        extern void ln_n58_volume_control_status(uint8_t out[64]);
        extern void ln_n58_volume_control_tables(uint32_t out[16]);
        extern void ln_n58_volume_control_logs(uint32_t out[16]);
        extern void ln_n58_volume_recovery_status(uint32_t out[16]);
        if(index){uint32_t v[16];
            if(index==3)ln_n58_volume_recovery_status(v);
            else if(index==2)ln_n58_volume_control_logs(v);else ln_n58_volume_control_tables(v);
            for(unsigned n=0;n<16;n++)put(response+4*n,v[n]);
        }else ln_n58_volume_control_status(response);
        reply(response,64,size);return;
#endif
    }else if(type==0xc0&&request==0xae&&!value&&!index&&size==64){
        struct ln_n58_orientation_state o;ln_n58_input_orientation_snapshot(&o);
        const uint8_t magic[]={'L','N','N','4','O','R','I','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        const uint32_t v[]={o.current,o.candidate,o.face,o.locked,o.changes,o.samples,o.rejected,
            o.candidate_since,o.candidate_samples,o.last_sample,o.have_sample,o.have_candidate,0,0};
        /* Accepted sensor pose only. B4 separately reports queued/completed
         * frame poses; the last words grant no persisted-lock authority. */
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xaf&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','M','O','T','2'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        uint32_t v[14];ln_n58_accel_diagnostics(v);
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
#ifdef LINNET_N58_ROOT_PREPARE_CANDIDATE
    }else if(type==0x40&&request==0xc3&&index==0x4c4e&&!size&&ln_n58_root_prepare_begin(value)){
        reply(0,0,0);return;
    }else if(type==0xc0&&request==0xc3&&!value&&!index&&size==64){
        const uint8_t magic[8]={'L','N','N','4','R','T','P','1'};uint32_t state[14];ln_n58_root_prepare_status(state);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,state[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xc4&&size&&size<=64&&ln_n58_root_prepare_read(index,value,response,size)){
        reply(response,size,size);return;
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
    }else if(type==0x40&&request==0xc7&&value==0x4c4e&&!index&&!size&&ln_n58_root_prepare_commission()){
        reply(0,0,0);return;
    }else if(type==0xc0&&request==0xc7&&!value&&!index&&size==64){
        const uint8_t magic[8]={'L','N','N','4','I','C','M','1'};uint32_t state[14];
        ln_n58_root_prepare_commission_status(state);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,state[n]);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_ROOT_PROGRAM_CANDIDATE
    }else if(type==0x40&&request==0xc5&&value==0x4c4e&&!index&&!size&&ln_n58_root_prepare_publish()){
        reply(0,0,0);return;
    }else if(type==0xc0&&request==0xc5&&!value&&!index&&size==64){
        const uint8_t magic[8]={'L','N','N','4','R','P','U','1'};uint32_t state[14];
        ln_n58_root_prepare_publication_status(state);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,state[n]);reply(response,64,size);return;
#endif
#endif
    }else if(type==0xc0&&request==0xb0&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','T','C','2'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        uint32_t v[14];ln_n58_rtc_diagnostics(v);
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb1&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','P','W','R','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        uint32_t v[14];ln_n58_pmu_diagnostics(v);
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb2&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','B','A','T','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        uint32_t v[14];ln_n58_battery_diagnostics(v);
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb3&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','D','M','A','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        extern void ln_n58_nand_dma_status(uint32_t out[8]);
        uint32_t v[8];ln_n58_nand_dma_status(v);
        for(unsigned n=0;n<8;n++)put(response+8+4*n,v[n]);
        put(response+40,(uintptr_t)setup_bytes);put(response+44,(uintptr_t)response);
        put(response+48,ln_n58_mmu_dma_range((uintptr_t)setup_bytes,sizeof setup_bytes));
        put(response+52,ln_n58_mmu_dma_range((uintptr_t)response,sizeof response));
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb4&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','O','T','2'};
        uint32_t v[32];if(ln_display_target_diagnostics(10,v)!=14)goto stall;
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb5&&!value&&index>=4&&index<8&&size==64){
        const uint8_t magic[]={'L','N','N','4','B','B','A','1'};
        extern void ln_n58_volume_factory_audit_status(unsigned ce,uint32_t out[14]);
        uint32_t v[14];ln_n58_volume_factory_audit_status(index-4u,v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb5&&!value&&index<4&&size==64){
        const uint8_t magic[]={'L','N','N','4','B','B','T','1'};
        extern void ln_n58_volume_factory_status(unsigned ce,uint32_t out[14]);
        uint32_t v[14];ln_n58_volume_factory_status(index,v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb6&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','C','D','C','1'};
        uint32_t v[14];ln_n58_codec_observation(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb7&&!value&&index<4&&size==64){
        const uint8_t magic[]={'L','N','N','4','V','F','L','1'};
        extern void ln_n58_volume_vfl_status(unsigned ce,uint32_t out[14]);
        uint32_t v[14];ln_n58_volume_vfl_status(index,v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xba&&!value&&index<3&&size==64){
        const uint8_t magic[]={'L','N','N','4','F','R','E','1'};
        extern void ln_n58_volume_free_status(unsigned index,uint32_t out[14]);
        uint32_t v[14];ln_n58_volume_free_status(index,v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb8&&!value&&index==3&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','T','O','1'};
        extern void ln_n58_rtc_calendar_observation(uint32_t out[14]);
        uint32_t v[14];ln_n58_rtc_calendar_observation(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb8&&!value&&index==2&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','T','G','1'};
        extern void ln_n58_rtc_calendar_timing(uint32_t out[14]);
        uint32_t v[14];ln_n58_rtc_calendar_timing(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb8&&!value&&index==1&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','T','D','1'};
        extern void ln_n58_rtc_calendar_detail(uint32_t out[14]);
        uint32_t v[14];ln_n58_rtc_calendar_detail(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb8&&!value&&!index&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','T','W','1'};
        extern void ln_n58_rtc_calendar_diagnostics(uint32_t out[14]);
        uint32_t v[14];ln_n58_rtc_calendar_diagnostics(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb9&&!value&&index==3&&size==64){
        const uint8_t magic[]={'L','N','N','4','C','L','P','1'};
        extern void ln_n58_clock_policy_diagnostics(uint32_t out[14]);
        uint32_t v[14];ln_n58_clock_policy_diagnostics(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb9&&!value&&index==2&&size==64){
        const uint8_t magic[]={'L','N','N','4','C','Y','C','1'};
        uint32_t v[14]={0};
#ifdef LINNET_N58_CLOCK_MEASURE_CANDIDATE
        extern void ln_arm1176_performance_diagnostics(uint32_t out[14]);
        ln_arm1176_performance_diagnostics(v);
#endif
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xb9&&!value&&index<2&&size==64){
        const uint8_t magic[]={'L','N','N','4','C','L','K','1'};
        extern bool ln_n58_clock_observation(unsigned selector,uint32_t out[14]);
        uint32_t v[14];if(!ln_n58_clock_observation(index,v))goto stall;
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
#ifdef LINNET_N58_RECOVERY_CANDIDATE
#ifdef LINNET_N58_RAM_MAINTENANCE
    }else if(type==0xc0&&request==0xd0&&!value&&index<9u&&size==64){
        if(!ln_n58_recovery_maintenance_observe(index,response))goto stall;
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xd1&&size&&size<=64u){
        uint32_t offset=(uint32_t)value|((uint32_t)(index>>8)<<16);
        if(!ln_n58_recovery_maintenance_read(index&255u,offset,size,response))goto stall;
        reply(response,size,size);return;
    }else if(type==0xc0&&request==0xd2&&!value&&!index&&size==64){
        if(!ln_n58_recovery_maintenance_control(response))goto stall;
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xd3&&size==64){
        if(!ln_n58_recovery_maintenance_media((uint32_t)value|((uint32_t)index<<16),response))goto stall;
        reply(response,64,size);return;
    }else if(type==0xc0&&request==0xd5&&size&&size<=64u){
        if(!ln_n58_recovery_maintenance_physical((uint32_t)value|((uint32_t)index<<16),size,response))goto stall;
        reply(response,size,size);return;
    }else if(type==0xc0&&request==0xd4&&!value&&!index&&size==64){
        if(!ln_n58_recovery_maintenance_retirement(response))goto stall;
        reply(response,64,size);return;
#endif
    }else if(type==0xc0&&request==0xbb&&!value&&index<4u&&size==64){
        const uint8_t magic[]={'L','N','N','4','R','C','0',(uint8_t)('1'+index)};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        uint32_t v[14]={0};
        if(index==3u)ln_n58_recovery_media_failure(v);
        else if(index==2u){
            extern void ln_n58_volume_namespace_status(uint32_t out[14]);
            ln_n58_volume_namespace_status(v);
        }else if(index)ln_n58_recovery_capabilities(v);else ln_n58_recovery_diagnostics(v);
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
#if defined(LINNET_N58_RECOVERY_WRITE_CANDIDATE) && !defined(LINNET_N58_RAM_QUARANTINE)
    }else if(type==0x40&&request==0xbb&&value==0x4c4e&&index==1u&&!size){
        if(!ln_n58_recovery_rollback_audit())goto stall;
        reply(0,0,0);return;
    }else if(type==0x40&&request==0xbb&&value==0x4c4e&&index==2u&&!size){
        if(!ln_n58_recovery_capture())goto stall;
        reply(0,0,0);return;
#endif
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_CANDIDATE
    }else if(type==0xc0&&request==0xbc&&!value&&!index&&size==64){
        extern void ln_n58_boot_settings_status(uint32_t out[14]);
        const uint8_t magic[]={'L','N','N','4','B','S','0','1'};
        uint32_t v[14];ln_n58_boot_settings_status(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_AUDIO_CANDIDATE
    }else if(type==0xc0&&request==0xbf&&!value&&index<=9u&&size==64){
        static const uint8_t magic[10][8]={{'L','N','N','4','A','U','D','1'},
            {'L','N','N','4','P','C','M','1'},{'L','N','N','4','P','C','T','1'},
            {'L','N','N','4','C','R','D','1'},{'L','N','N','4','R','S','T','1'},
            {'L','N','N','4','A','I','N','1'},{'L','N','N','4','A','C','L','1'},
            {'L','N','N','4','C','L','K','1'},{'L','N','N','4','A','T','M','1'},
            {'L','N','N','4','M','U','S','1'}};
        uint32_t v[14];
        if(index==9u)ln_n58_music_diagnostics(v);
        else if(index==8u)ln_n58_audio_timing_diagnostics(v);
        else if(index==7u)ln_n58_pcm_serial_diagnostics(v);
        else if(index>=5u)ln_n58_audio_initial_diagnostics(index-5u,v);
        else if(index==4u)ln_n58_audio_reset_diagnostics(v);
        else if(index==3u)ln_n58_audio_register_diagnostics(v);
        else if(index==2u)ln_n58_pcm_transfer_diagnostics(v);
        else if(index)ln_n58_pcm_diagnostics(v);else ln_n58_audio_diagnostics(v);
        for(unsigned n=0;n<8;n++)response[n]=magic[index][n];
        for(unsigned n=0;n<14;n++)put(response+8+4*n,v[n]);reply(response,64,size);return;
    }else if(type==0x40&&request==0xbf&&index==0x4c4e&&!size){
        if(!ln_n58_audio_request(value))goto stall;
        reply(0,0,0);return;
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE
    }else if(type==0x40&&request==0xbd&&value==0x4c4e&&!index&&!size){
        extern bool ln_n58_boot_settings_arm(void);
        if(!ln_n58_boot_settings_arm())goto stall;
        reply(0,0,0);return;
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE
    }else if(type==0x40&&request==0xbe&&value==0x4c4e&&!index&&!size){
        extern bool ln_n58_boot_settings_interrupt(void);
        if(!ln_n58_boot_settings_interrupt())goto stall;
        reply(0,0,0);return;
#endif
    }else if(type==0x40&&request==0xa5&&value==0x4c4e&&!index&&!size){
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
        if(!ln_n58_root_prepare_commission_return_ready())goto stall;
#endif
#ifdef LINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE
        extern bool ln_n58_volume_relocation_return_ready(void);
        if(!ln_n58_volume_relocation_return_ready())goto stall;
#endif
#if defined(LINNET_N58_BOOT_SETTINGS_CANDIDATE) || defined(LINNET_N58_ROOT_PROGRAM_CANDIDATE)
        extern bool ln_n58_volume_boot_unsafe(void);
        if(ln_n58_volume_boot_unsafe())goto stall;
#endif
#ifdef LINNET_N58_RECOVERY_CANDIDATE
        if(!ln_n58_recovery_return_ready())goto stall;
#endif
        return_pending=true;reply(0,0,0);return;
#endif
    }
stall:
    IN(0)|=STALL;OUT(0)|=STALL;receive();
}
bool ln_n58_os_usb_fault(void){
    fault_mode=true;return_pending=false;
#ifdef LINNET_N58_LINK_CANDIDATE
    link_in_active=link_in_complete=false;link_in_bytes=0;
#endif
    return initialized&&!failure;
}
bool ln_n58_os_usb_init(void){
    if(fault_mode)return false;
    if(initialized)return !failure;
    if(!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init())return false;
    if(!ln_n58_mmu_dma_range((uintptr_t)setup_bytes,sizeof setup_bytes)||
       !ln_n58_mmu_dma_range((uintptr_t)response,sizeof response))return false;
    failure=false;return_pending=false;stop_proof=0;
#ifdef LINNET_N58_LINK_CANDIDATE
    ln_n58_link_init();
#endif
    STARTUP_TRACE(101,0);
    REG(0x3c500048u)&=~4u;REG(0x3c50004cu)&=~8u;
    USB(0xe00)&=~3u;USB(0x804)|=2u;(void)ln_s5l8720_delay_us(10000);
    REG(0x3c400000u)=0;REG(0x3c40001cu)=1;REG(0x3c400044u)=0xe3f;
    REG(0x3c400004u)=(REG(0x3c400004u)&~2u)|1u;
    REG(0x3c400008u)|=1u;(void)ln_s5l8720_delay_us(10000);
    REG(0x3c400008u)&=~1u;(void)ln_s5l8720_delay_us(10000);
    STARTUP_TRACE(102,0);
    if(!wait(&USB(0x10),1u<<31,1u<<31))return false;
    STARTUP_TRACE(103,0);
    USB(0x10)=1;if(!wait(&USB(0x10),1,0)||!wait(&USB(0x10),1u<<31,1u<<31))return false;
    USB(0x24)=0x100;USB(0x28)=(0x80u<<16)|0x100u;
    STARTUP_TRACE(104,0);
    USB(0x10)=(1u<<4)|(1u<<5)|(16u<<6);if(!wait(&USB(0x10),0x30,0))return false;
    USB(0xc)=8u|(5u<<10);USB(8)=0x2a;
    USB(0x800)=4;USB(0x810)=9;USB(0x814)=9;USB(0x81c)=0x10001;
    USB(0x18)=(1u<<12)|(1u<<13)|(1u<<18)|(1u<<19);
    USB(0x14)=UINT32_MAX;bus_reset();USB(0x804)=2;
    (void)ln_s5l8720_delay_us(10000);USB(0x804)=0;initialized=true;STARTUP_TRACE(105,0);return true;
}
bool ln_n58_os_usb_poll(void){
    if(!initialized||failure)return false;
    uint32_t status=USB(0x14);
    if(status&(1u<<12)){USB(0x14)=1u<<12;bus_reset();}
    if(status&(1u<<13)){USB(0x14)=1u<<13;receive();}
    uint32_t incoming=IN(8),outgoing=OUT(8);IN(8)=incoming;OUT(8)=outgoing;
    /* Completion transfers ownership of uncached setup/response buffers.
     * The compiler and CPU must observe DMA writes before parsing SETUP. */
    ln_arm1176_barrier();
#ifdef LINNET_N58_LINK_CANDIDATE
    if(!fault_mode&&link_in_active&&(incoming&1u))link_in_complete=true;
    if(!fault_mode&&link_in_active&&link_in_complete&&(outgoing&1u)){
        uint32_t retired=link_in_bytes;
        link_in_active=link_in_complete=false;link_in_bytes=0;
        ln_n58_link_retire(retired);
    }
#endif
    /* A following SETUP can share this poll with the acknowledged A5 status.
     * Complete the latched return before processing that next request. */
    if(return_pending&&(incoming&1u))ln_n58_os_return();
    if(outgoing&8u)setup();else if(outgoing&1u)receive();
    if((incoming&1u)&&!(outgoing&8u)){
        if(return_pending)ln_n58_os_return();
        receive();
    }
#ifdef LINNET_N58_AUDIO_CANDIDATE
    /* Apply only after a completed IN status acknowledgement. Codec delays
     * never hold a SETUP request open or run from an interrupt handler. */
    if(!fault_mode&&(incoming&1u))ln_n58_audio_control_poll();
#endif
    return !failure;
}
