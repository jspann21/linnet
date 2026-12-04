/* Native N58 platform ownership. No ARM926 aliases, Classic disk-mode jumps
 * or speculative retail-image calls. Unsupported transitions fail explicitly. */
#include "hal/api/platform.h"
#include "hal/api/core.h"
#include "hal/api/display.h"
#ifdef LINNET_AUDIO
#include "hal/api/audio.h"
#include "pcm_dma.h"
#endif
#include "hal/arm1176/state.h"
#include "hal/arm1176/mmu.h"
#include "timer.h"
#include "deadline.h"
#include "watchdog.h"
#include "native_boot.h"
#include "irq.h"
#include "nand_read.h"
#include "wheel.h"
#include "os_usb.h"
#include "memory_layout.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "recovery.h"
#include "boot/include/linnet_bytes.h"
#include "services/storage/storage.h"
#include "disk_mode.h"
#endif
#include "targets/nano4g-n58s/motion.h"
#include "targets/nano4g-n58s/board.h"
#include "targets/nano4g-n58s/battery.h"
#include "targets/nano4g-n58s/rtc_calendar.h"
#include "boot/include/linnet_boot.h"
#include "targets/nano4g-n58s/bootstrap/startup_selection.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
static uint32_t progress_time;
static bool dma_stopped;
extern bool ln_n58_nand_dma_idle(void);
uint32_t ln_time_us(void){return ln_s5l8720_time_us();}
uintptr_t ln_platform_uncached_address(uintptr_t address){return address;}
_Noreturn void ln_platform_hardware_reset(void){
    __asm__ volatile("msr cpsr_c,#0xd3":::"memory");
    REG(0x3c800000u)=0x100000u;ln_arm1176_barrier();for(;;)__asm__ volatile("nop");
}
void ln_platform_quiesce(void){dma_stopped=ln_n58_os_usb_stop();}
bool ln_platform_dma_idle(void){
    struct ln_n58_reader_status reader;ln_n58_reader_snapshot(&reader);
#ifdef LINNET_AUDIO
    if(!ln_n58_pcm_idle())return false;
#endif
    return dma_stopped&&ln_n58_os_usb_stop_proof()==0x2f&&ln_n58_nand_dma_idle()&&
        reader.phase!=LN_N58_READER_READING&&ln_arm1176_runtime_ready();
}
bool ln_platform_audio_idle(void){
#ifdef LINNET_AUDIO
    struct ln_audio_status audio;ln_audio_snapshot(&audio);
    return !audio.initialized&&!audio.playing&&!audio.fault&&ln_n58_pcm_idle();
#else
    return false; /* codec power-down is not yet admitted */
#endif
}
bool ln_platform_set_disk_mode(bool enabled){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    return !enabled&&ln_n58_recovery_os_quiesce();
#else
    (void)enabled;return false;
#endif
}
bool ln_platform_enter_disk_mode(uint32_t sector_bytes){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    static char serial[17];uint32_t captured;
    if(!ln_storage_quiesce_ready()||ln_storage_native_update_frozen()||
       !ln_platform_audio_idle()||!ln_platform_dma_idle()||
       !ln_n58_recovery_os_disk_identity(serial,&captured)||captured!=sector_bytes)return false;
    ln_n58_disk_mode(serial,sector_bytes,true);
    char returned[17];uint32_t logical;
    if(!ln_platform_dma_idle())ln_n58_disk_return_failed(LN_N58_DISK_DMA);
    if(!ln_n58_recovery_os_disk_identity(returned,&logical)||logical!=captured||
       !ln_bytes_equal((const uint8_t *)serial,(const uint8_t *)returned,sizeof returned))
        ln_n58_disk_return_failed(LN_N58_DISK_IDENTITY);
    return true;
#else
    (void)sector_bytes;return false;
#endif
}
bool ln_platform_decode_retail_payload(uint8_t *payload,uint32_t bytes){(void)payload;(void)bytes;return false;}
void ln_platform_boot_candidate(bool candidate){(void)candidate; /* no durable attempt writer yet */}
uint32_t ln_platform_clock_divider(void){return REG(0x3c500004u);}
void ln_platform_cache_marker(uint32_t value){REG(LINNET_MAILBOX_ADDRESS-4u)=value;}
void ln_watchdog_feed(void){progress_time=ln_time_us();ln_core_watchdog_feed();}
bool ln_watchdog_expired(void){return ln_time_us()-progress_time>=1000000u;}
uint32_t ln_platform_boot_clock_ready(void){return 1; /* preserve admitted clocks */}
int ln_platform_enter(const uint8_t *payload,uint32_t bytes,uint32_t load,uint32_t entry){
    extern const uint8_t ln_persistent_enter_begin[],ln_persistent_enter_end[];
    uintptr_t source=(uintptr_t)payload;
    uint32_t stub=(uint32_t)(ln_persistent_enter_end-ln_persistent_enter_begin);
    if(!bytes||bytes>LINNET_OS_CAPACITY||load!=LINNET_LOAD_ADDRESS||entry<load||
       entry-load>=bytes||(entry&3u)||source<LINNET_STAGE_ADDRESS||
       source>=LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY||
       bytes>LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY-source||stub>LN_N58_HANDOFF_BYTES||
       !ln_arm1176_runtime_ready())return 0;
#ifdef LINNET_AUDIO
    if(!ln_audio_stop()||!ln_n58_pcm_idle())return 0;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_storage_quiesce()||!ln_n58_recovery_os_quiesce())return 0;
#endif
    ln_core_watchdog_disarm();
    if(!ln_s5l8720_deadline_close()||!ln_s5l8720_irq_shutdown()||
       !ln_n58_rtc_calendar_close()||!ln_n58_battery_close()||!ln_n58_accel_close()||!ln_s5l8720_wheel_close()||!ln_display_quiesce())return 0;
#ifdef LINNET_N58_STANDALONE_CANDIDATE
    if(!ln_n58_board_light_restore())return 0;
#endif
    ln_platform_quiesce();if(!ln_platform_dma_idle())return 0;
    if(!ln_core_cache_disable()||!ln_arm1176_physical_entry_ready())return 0;
    uint8_t *code=(uint8_t *)(uintptr_t)LN_N58_HANDOFF_START;
    for(unsigned n=0;n<stub;n++)code[n]=ln_persistent_enter_begin[n];
    if(!ln_arm1176_code_publish(code,stub))return 0;
    ((void (*)(const uint8_t *,uint32_t,uint32_t,uint32_t))(uintptr_t)code)(payload,bytes,load,entry);
    return 0;
}
_Noreturn void ln_n58_platform_enter_recovery(const uint8_t *image,const struct ln_image_info *info,
    unsigned slot_bytes){
    volatile uint32_t *mailbox=(volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+LN_N58_RECOVERY_UPDATE_OFFSET);
    volatile uint8_t *build=(volatile uint8_t *)(mailbox+1);
    for(unsigned n=0;n<32u;n++)build[n]=info->build_id[n];
    mailbox[9]=slot_bytes;
    ln_arm1176_barrier();mailbox[0]=LN_N58_RECOVERY_UPDATE_READY;ln_arm1176_barrier();
    (void)ln_platform_enter(image+128,info->payload_size,info->load_address,info->entry_address);
    ln_platform_hardware_reset();
}

int ln_platform_enter_retail(const uint8_t *payload,uint32_t bytes){(void)payload;(void)bytes;return 0;}
#ifdef LINNET_N58_BRINGUP
static _Noreturn void return_failed(volatile uint32_t *saved,uint32_t stage){
    saved[18]=stage;ln_arm1176_barrier();ln_platform_hardware_reset();
}
#endif
static void return_to_loader(uint32_t tag){
    (void)tag;
#ifdef LINNET_AUDIO
    if(!ln_audio_stop()||!ln_n58_pcm_idle())return;
#endif
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_storage_quiesce()||!ln_n58_recovery_os_quiesce())return;
#endif
#ifdef LINNET_N58_BRINGUP
    __asm__ volatile("msr cpsr_c,#0xd3":::"memory");
    /* The developer RAM loader publishes an immutable SRAM return image's
     * extent/CRC in the retained handoff. Never branch to unidentified RAM. */
    volatile uint32_t *saved=(volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x100u);
    saved[16]=LN_N58_RETURN_TAG;saved[17]=1;saved[18]=0;saved[20]=saved[3];saved[31]=0;
    if(saved[0]!=0x31524e4cu||saved[1]!=0x22000050u||!saved[2]||saved[2]>0xffb0u)return_failed(saved,1);
    saved[19]=ln_crc32((const void *)(uintptr_t)saved[1],saved[2]);
    if(saved[19]!=saved[3])return_failed(saved,1);
    saved[17]=2;ln_arm1176_barrier();
    REG(0x38e00014u)=1u<<8;REG(0x38e0001cu)=1u<<8;REG(0x38e0000cu)&=~(1u<<8);
    bool closed=ln_s5l8720_watchdog_close();
    struct ln_s5l8720_watchdog_status watchdog;ln_s5l8720_watchdog_snapshot(&watchdog);
    saved[21]=watchdog.error;if(!closed)return_failed(saved,2);
    ln_core_watchdog_disarm();
    saved[17]=3;ln_arm1176_barrier();closed=ln_s5l8720_deadline_close();
    struct ln_s5l8720_deadline_status deadline;ln_s5l8720_deadline_snapshot(&deadline);
    saved[22]=deadline.error;if(!closed)return_failed(saved,3);
    saved[17]=4;ln_arm1176_barrier();closed=ln_s5l8720_irq_shutdown();
    saved[23]=REG(0x38e00010u);saved[24]=REG(0x38e01010u);if(!closed)return_failed(saved,4);
    saved[17]=5;ln_arm1176_barrier();
    if(!ln_n58_rtc_calendar_close())return_failed(saved,5);
    closed=ln_n58_battery_close();
    uint32_t adc[14];ln_n58_battery_diagnostics(adc);
    saved[25]=adc[1]<<16;if(!closed)return_failed(saved,5);
    closed=ln_n58_accel_close();
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    saved[25]|=motion.error;if(!closed)return_failed(saved,5);
    saved[17]=6;ln_arm1176_barrier();closed=ln_s5l8720_wheel_close();
    struct ln_s5l8720_wheel_status wheel;ln_s5l8720_wheel_snapshot(&wheel);
    saved[26]=wheel.error;if(!closed)return_failed(saved,6);
    saved[17]=7;ln_arm1176_barrier();closed=ln_n58_board_light_restore();
    struct ln_n58_board_state board;ln_n58_board_snapshot(&board);
    saved[27]=board.error;if(!closed)return_failed(saved,7);
    saved[17]=8;ln_arm1176_barrier();closed=ln_display_quiesce();
    struct ln_display_metrics display;ln_display_get_metrics(&display);
    saved[28]=display.last_error;if(!closed)return_failed(saved,8);
    saved[17]=9;ln_arm1176_barrier();closed=ln_n58_os_usb_stop();
    saved[29]=ln_n58_os_usb_stop_proof();if(!closed)return_failed(saved,9);
    if(!ln_n58_nand_dma_idle()){saved[24]|=0x80000000u;return_failed(saved,9);}
    if(!ln_core_cache_disable()||!ln_arm1176_physical_entry_ready())return_failed(saved,10);
    uint32_t memory[14];ln_arm1176_mmu_diagnostics(memory);
    volatile uint32_t *returned=(volatile uint32_t *)(uintptr_t)(LINNET_MAILBOX_ADDRESS+0x180u);
    for(unsigned n=0;n<14;n++)returned[n]=memory[n];
    struct ln_arm1176_state cpu;if(!ln_arm1176_snapshot(&cpu))return_failed(saved,10);
    saved[30]=cpu.control;
    uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c12,c0,0\nmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
    saved[17]=10;saved[31]=1;ln_arm1176_barrier();
    /* An explicit entry argument distinguishes this completed return from a
     * cold bootstrap even when retained DRAM still contains an old receipt.
     * Older SRAM shells ignore r0; the memory-policy receipt stays untouched. */
    ((void (*)(uint32_t))(uintptr_t)saved[1])(tag);
#endif
    ln_platform_hardware_reset();
}
void ln_n58_os_return(void){return_to_loader(LN_N58_RETURN_TAG);}
#ifdef LINNET_N58_RECOVERY_LINK_CANDIDATE
_Noreturn void ln_n58_startup_return_to_apple(void){
    return_to_loader(LN_N58_RETURN_APPLE);
    ln_platform_hardware_reset();
}
#endif
