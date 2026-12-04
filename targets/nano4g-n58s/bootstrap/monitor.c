/* Linnet's initial S5L8720 SRAM monitor. No flash-writing commands.
 * Hardware references: target README, original S5L8720 USB loader, and the
 * project's S5L8702 DWC driver. Code and protocol are owned by Linnet. */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "monitor_build.h"
#include "boot_trace.h"
#ifdef LINNET_N58_EMBEDDED_SDRAM
#include "embedded_runtime.h"
extern const uint8_t ln_n58_embedded_runtime_start[],ln_n58_embedded_runtime_end[];
static uint32_t autoboot_status,autoboot_memory_status,autoboot_copy_status;
#endif
#ifdef LINNET_N58_EMBEDDED_APPLE
#include "embedded_apple.h"
extern const uint8_t ln_n58_embedded_apple_start[],ln_n58_embedded_apple_end[];
#endif
#if !defined(LINNET_N58_APPLE_HANDOFF) && !defined(LINNET_N58_SDRAM_RUNTIME) && !defined(LINNET_N58_BOOT_BACKUP)
#define LINNET_N58_CAN_ENTER_SDRAM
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
static uint8_t setup_bytes[64] __attribute__((aligned(32)));
static uint8_t response[64] __attribute__((aligned(32)));
#ifdef LINNET_N58_RAW_READOUT_V2
/* A control transfer spans ordinary EP0 packets. Keep the existing aligned
 * 64-byte DMA buffer; the stage stays immutable until completion or SETUP. */
static const volatile uint32_t readout_abi[4]={0x344e4e4cu,0x31424452u,1u,4352u};
static const uint8_t *readout_cursor;
static unsigned readout_remaining;
static void readout_cancel(void){readout_cursor=0;readout_remaining=0;}
#endif
static uint32_t requests, resets, configured;
static bool restart_pending, failure;
#ifdef LINNET_N58_BOOT_TRACE
static bool descriptor_seen;
#endif
static bool handoff_pending;
static bool nand_layout_handoff;
static bool apple_payload_handoff;
#ifdef LINNET_N58_CAN_ENTER_SDRAM
static bool sdram_pending;
static uint32_t memory_image_bytes;
#endif
static uint32_t upload_size,upload_written;
static uint8_t *const stage=(uint8_t *)(uintptr_t)0x22010000u;
extern const uint8_t ln_n58_handoff_start[],ln_n58_handoff_end[];
extern void ln_n58_nand_identify(uint8_t out[64]);
extern bool ln_n58_nand_dma_idle(void);
#ifdef LINNET_N58_NATIVE_PLATFORM_INFO
extern void ln_n58_native_platform_probe(uint8_t out[64]);
#endif
#ifdef LINNET_N58_NATIVE_IRQ_INFO
extern void ln_n58_native_irq_probe(uint8_t out[64]);
#endif
#ifdef LINNET_N58_NATIVE_TIMER
extern bool ln_s5l8720_time_init(void);
extern void ln_s5l8720_time_snapshot(uint8_t out[64]);
#endif
#ifdef LINNET_N58_NATIVE_PANEL
extern bool ln_n58_panel_active(void);
extern void ln_n58_native_panel_probe(unsigned action,uint8_t out[64]);
extern void ln_n58_native_panel_poll(void);
#endif
#ifdef LINNET_N58_NATIVE_I2C
extern bool ln_s5l8720_i2c_active(void);
extern void ln_n58_native_i2c_probe(unsigned value,unsigned index,uint8_t out[64]);
#endif
#ifdef LINNET_N58_NATIVE_MOTION
extern bool ln_n58_accel_active(void);
extern void ln_n58_native_motion_probe(unsigned action,uint8_t out[64]);
extern void ln_n58_native_motion_poll(void);
#endif
#ifdef LINNET_N58_NATIVE_BOARD
extern bool ln_n58_board_light_active(void);
extern void ln_n58_native_board_probe(unsigned action,uint8_t out[64]);
#endif
extern uint32_t ln_n58_nand_boot_read(unsigned,unsigned,uint8_t *);
extern uint32_t ln_n58_nand_raw_window(unsigned,unsigned,uint8_t *);
extern uint32_t ln_n58_fmi_buffer_roundtrip(const uint8_t *,uint8_t *);
#ifdef LINNET_N58_SDRAM_RUNTIME
extern void ln_n58_nand_metadata(unsigned,unsigned,unsigned,uint8_t out[64]);
extern void ln_n58_nand_metadata_corrected(unsigned,unsigned,unsigned,unsigned,uint8_t out[64]);
extern bool ln_n58_volume_busy(void);
extern void ln_n58_volume_begin(void);
extern void ln_n58_volume_poll(void);
extern void ln_n58_volume_abort(void);
extern void ln_n58_volume_status(uint8_t out[64]);
extern void ln_n58_volume_lookup(uint32_t,uint8_t out[64]);
extern uint32_t ln_n58_volume_read512(uint32_t,uint8_t out[512]);
static uint32_t metadata_session;
#endif
#ifdef LINNET_N58_FILESYSTEM_AUTOBOOT
extern void ln_n58_filesystem_poll(void);
#ifdef LINNET_N58_DEVELOPMENT_BOOT
extern void ln_n58_filesystem_development_step(void);
#endif
extern void ln_n58_filesystem_abort(void);
extern bool ln_n58_filesystem_busy(void);
extern void ln_n58_filesystem_status(uint8_t out[64]);
#ifdef LINNET_N58_NATIVE_IMAGE_READER
extern bool ln_n58_filesystem_image_request(unsigned action);
extern void ln_n58_filesystem_image_status(uint8_t out[64]);
#endif
#endif
#ifndef LINNET_N58_APPLE_HANDOFF
extern void ln_n58_lcd_probe(uint8_t out[64],bool active);
extern void ln_n58_lcd_status(uint8_t out[64],unsigned command);
extern void ln_n58_lcd_pattern(unsigned action,uint8_t out[64]);
extern void ln_n58_backlight_probe(unsigned action,uint8_t out[64]);
extern bool ln_n58_lcd_pattern_active(void);
extern bool ln_n58_backlight_active(void);
extern void ln_n58_i2c_prepare(unsigned action,uint8_t out[64]);
extern bool ln_n58_i2c_preparation_active(void);
extern void ln_n58_motion_probe(unsigned action,uint8_t out[64]);
extern bool ln_n58_motion_active(void);
extern void ln_n58_i2c_probe(unsigned,unsigned,unsigned,uint8_t out[64]);
extern void ln_n58_memory_prepare(uint8_t out[64]);
extern bool ln_n58_memory_read(uint32_t offset,uint8_t *out,unsigned bytes);
extern uint32_t ln_n58_memory_copy(uint32_t offset,const uint8_t *source,unsigned bytes);
extern uint32_t ln_n58_memory_fill(unsigned block,unsigned halfword);
extern bool ln_n58_memory_available(void);
#ifndef LINNET_N58_COMPACT_LOADER
static bool peripherals_active(void){return ln_n58_lcd_pattern_active()||ln_n58_backlight_active()||ln_n58_i2c_preparation_active()||ln_n58_motion_active();}
#else
static bool peripherals_active(void){
    bool active=false;
#ifdef LINNET_N58_NATIVE_PANEL
    active=active||ln_n58_panel_active();
#endif
#ifdef LINNET_N58_NATIVE_I2C
    active=active||ln_s5l8720_i2c_active();
#endif
#ifdef LINNET_N58_NATIVE_MOTION
    active=active||ln_n58_accel_active();
#endif
#ifdef LINNET_N58_NATIVE_BOARD
    active=active||ln_n58_board_light_active();
#endif
    return active;
}
#endif
static bool board_active(void){
#ifdef LINNET_N58_FILESYSTEM_AUTOBOOT
    if(ln_n58_filesystem_busy())return true;
#endif
#ifdef LINNET_N58_SDRAM_RUNTIME
    if(ln_n58_volume_busy())return true;
#endif
    return peripherals_active();
}
#else
static bool board_active(void){return false;}
#endif
#ifdef LINNET_N58_BOOT_BACKUP
extern uint32_t ln_n58_backup_admit(unsigned,unsigned);
extern uint32_t ln_n58_backup_program(unsigned,unsigned,const uint8_t *);
extern uint32_t ln_n58_backup_erase(unsigned);
#endif
#ifdef LINNET_N58_BOOT_INSTALL
extern uint32_t ln_n58_boot_source_admit(unsigned,unsigned);
extern uint32_t ln_n58_boot_image_check(const uint8_t *,unsigned);
extern uint32_t ln_n58_boot_begin_install(const uint8_t *,unsigned);
extern uint32_t ln_n58_boot_begin_restore(void);
extern uint32_t ln_n58_boot_transaction_page(unsigned,const uint8_t *);
extern void ln_n58_boot_transaction_status(uint8_t out[64]);
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
extern uint32_t ln_n58_boot_guarded_context(unsigned,unsigned);
#endif
#endif
#ifdef LINNET_N58_APPLE_HANDOFF
extern void ln_n58_apple_handoff(void);
extern bool ln_n58_apple_handoff_ready(void);
extern void ln_n58_apple_handoff_jump(void);
extern uint32_t ln_n58_apple_handoff_status;
extern uint32_t ln_n58_apple_handoff_bank;
static bool apple_jump_pending;
#endif
static const uint8_t build_id[32]=LINNET_N58_MONITOR_BUILD;
/* Keep the existing Apple DFU driver during this RAM-only investigation.
 * Production Linnet Link and installation remain separate qualification gates. */
static const uint8_t device[]={18,1,0,2,0,0,0,64,0xac,5,0x25,0x12,1,0x12,1,2,0,1};
static const uint8_t config[]={9,2,27,0,1,1,0,0x80,50,
    9,4,0,0,0,0xfe,1,2,0,9,0x21,2,0,0,0,8,0x10,1};
static const uint8_t language[]={4,3,9,4};
static const uint8_t manufacturer[]={14,3,'L',0,'i',0,'n',0,'n',0,'e',0,'t',0};
static const uint8_t product[]={40,3,'L',0,'i',0,'n',0,'n',0,'e',0,'t',0,' ',0,
    'N',0,'a',0,'n',0,'o',0,' ',0,'M',0,'o',0,'n',0,'i',0,'t',0,'o',0,'r',0};
static uint16_t get16(const uint8_t *p){return (uint16_t)(p[0]|((uint16_t)p[1]<<8));}
static void put32(uint8_t *p,uint32_t n){for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(n>>(8*i));}
static void barrier(void){uint32_t zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,4"::"r"(zero):"memory");}
static uint32_t checksum(const uint8_t *data,uint32_t bytes){
    uint32_t crc=~0u;
    for(uint32_t i=0;i<bytes;i++){crc^=data[i];for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^(0xedb88320u&-(crc&1u));}
    return ~crc;
}
#if defined(LINNET_N58_DEVELOPMENT_BOOT) || defined(LINNET_N58_INSTALLATION_BINDING)
uint32_t ln_crc32(const uint8_t *data,size_t bytes){return checksum(data,(uint32_t)bytes);}
#endif
static void delay(void){for(volatile uint32_t n=0;n<1000000u;n++)__asm__ volatile("nop");}
static bool wait(volatile uint32_t *reg,uint32_t mask,uint32_t value){
    for(uint32_t n=0;n<2000000u;n++)if((*reg&mask)==value)return true;
    failure=true;return false;
}
static _Noreturn void reset_cpu(void){
    REG(0x3c800000u)=0x100000u;
    for(;;)__asm__ volatile("nop");
}
#ifndef LINNET_N58_MINIMAL_RECOVERY
void ln_n58_usb_hardware_snapshot(uint8_t out[64]){
    /* Read-only DWC facts, not endpoint/DMA allocation authority. Offsets:
     * Linux drivers/usb/dwc2/hw.h (Synopsys definitions, BSD-3-Clause option).
     * https://github.com/torvalds/linux/blob/master/drivers/usb/dwc2/hw.h */
    static const uint16_t offsets[]={0x40,0x44,0x48,0x4c,0x50,0x24,0x28,
                                     0x2c,0,8,0xc,0x10,0x800,0x804};
    static const uint8_t magic[8]={'L','N','N','4','U','H','W','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    for(unsigned n=0;n<14;n++)put32(out+8+4*n,USB(offsets[n]));
}
#endif
static _Noreturn void enter_monitor(void){
    uint8_t *code=(uint8_t *)(uintptr_t)0x2202e000u;
    uint32_t bytes=(uint32_t)(ln_n58_handoff_end-ln_n58_handoff_start);
    if(bytes>256)reset_cpu();
    for(uint32_t i=0;i<bytes;i++)code[i]=ln_n58_handoff_start[i];
    USB(0x804)|=2u;USB(0x18)=0;ln_n58_trace_usb(70,0);
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(71,1);reset_cpu();}
    USB(0x10)=1;
    if(!wait(&USB(0x10),1,0)){ln_n58_trace_usb(71,2);reset_cpu();}
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(71,3);reset_cpu();}
    ln_n58_trace_usb(72,0);
    barrier();
#ifdef LINNET_N58_CAN_ENTER_SDRAM
    if(sdram_pending){
        if(!ln_n58_memory_available())reset_cpu();
        uint32_t zero=0;
        __asm__ volatile("mcr p15,0,%0,c7,c5,0\n\tmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
        ((void (*)(void))(uintptr_t)0x08000000u)();reset_cpu();
    }
#endif
    uint32_t destination=nand_layout_handoff?0x22000000u:0x22000050u;
    uint32_t entry=nand_layout_handoff?0x22000600u:0x22000050u;
    if(apple_payload_handoff)destination=entry=0x22026000u;
    ((void (*)(uint8_t *,uint8_t *,uint32_t,uint32_t))(uintptr_t)code)(stage,(uint8_t *)(uintptr_t)destination,upload_size,entry);
    reset_cpu();
}
#ifdef LINNET_N58_EMBEDDED_SDRAM
#ifdef LINNET_N58_PUBLISH_DEVELOPMENT_RETURN
uint32_t ln_n58_guarded_return_tag;
#endif
#ifdef LINNET_N58_GUARDED_RECOVERY_SOURCE
#include "startup_selection.h"
static bool guarded_force_shell;
static unsigned guarded_reason;
extern _Noreturn void ln_n58_monitor(void);
static _Noreturn void guarded_shell(unsigned reason){
    guarded_reason=reason<=6u?reason:0u;guarded_force_shell=true;ln_n58_monitor();
}
#endif
#ifdef LINNET_N58_EMBEDDED_APPLE
static void boot_embedded_apple(void){
    autoboot_status=9;
    uint32_t bytes=(uint32_t)(ln_n58_embedded_apple_end-ln_n58_embedded_apple_start);
#ifdef LINNET_N58_APPLE_STORED_BYTES
    extern bool ln_n58_runtime_unpack(const uint8_t *,unsigned,uint8_t *,unsigned);
    if(bytes!=LINNET_N58_APPLE_STORED_BYTES||LINNET_N58_APPLE_BYTES>0x5000u||
       checksum(ln_n58_embedded_apple_start,bytes)!=LINNET_N58_APPLE_STORED_CRC||
       !ln_n58_runtime_unpack(ln_n58_embedded_apple_start,bytes,
            (uint8_t *)(uintptr_t)0x22026000u,LINNET_N58_APPLE_BYTES))return;
    bytes=LINNET_N58_APPLE_BYTES;barrier();autoboot_status=10;
#else
    if(bytes!=LINNET_N58_APPLE_BYTES||bytes>0x5000u)return;
    volatile uint32_t *destination=(volatile uint32_t *)(uintptr_t)0x22026000u;
    const uint32_t *source=(const uint32_t *)(const void *)ln_n58_embedded_apple_start;
    for(unsigned n=0;n<bytes/4;n++)destination[n]=source[n];
    barrier();autoboot_status=10;
    for(unsigned n=0;n<bytes/4;n++)if(destination[n]!=source[n])return;
#endif
    if(checksum((const uint8_t *)(uintptr_t)0x22026000u,bytes)!=LINNET_N58_APPLE_CRC)return;
    autoboot_status=11;
    USB(0x804)|=2u;USB(0x18)=0;ln_n58_trace_usb(50,0);
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(51,1);return;}
    USB(0x10)=1;
    if(!wait(&USB(0x10),1,0)){ln_n58_trace_usb(51,2);return;}
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(51,3);return;}
    ln_n58_trace_usb(52,0);
    barrier();uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c5,0\n\tmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
    autoboot_status=12;
    ((void (*)(void))(uintptr_t)0x22026000u)();
    autoboot_status=13;
}
#endif
static void boot_embedded_runtime(void){
#ifdef LINNET_N58_EMBEDDED_APPLE
    /* D1759 STATUSB (0x05), input 2 bit 0, is active-low Hold on N58.
     * Require two consistent, fully restored reads. Never assume unlocked
     * after a bus failure or use the Classic's different PMU register. */
    uint8_t first[64],second[64];autoboot_status=7;
    ln_n58_trace(10,0);ln_n58_i2c_probe(0x73,5,1,first);
    ln_n58_trace_pmu(0,first);ln_n58_trace(11,first[8]);
    ln_n58_trace(12,0);ln_n58_i2c_probe(0x73,5,1,second);
    ln_n58_trace_pmu(1,second);ln_n58_trace(13,second[8]);
    unsigned hold_error=first[8]!=1?1:second[8]!=1?2:first[52]!=31?3:second[52]!=31?4:
                        ((first[16]^second[16])&1u)?5:0;
#ifdef LINNET_N58_GUARDED_RECOVERY_SOURCE
    unsigned guarded_hold=hold_error?2u:!(first[16]&1u);
#else
    if(hold_error){ln_n58_trace(14,hold_error);return;}
    if(!(first[16]&1u)){boot_embedded_apple();return;}
#endif
#endif
    autoboot_status=1;
    ln_n58_trace(20,0);
    ln_n58_memory_prepare(response);
    autoboot_memory_status=(uint32_t)response[8]|((uint32_t)response[9]<<8)|
        ((uint32_t)response[10]<<16)|((uint32_t)response[11]<<24);
    ln_n58_trace(21,autoboot_memory_status);
    if(autoboot_memory_status!=1||!ln_n58_memory_available()){
        ln_n58_trace(29,1);
#if defined(LINNET_N58_EMBEDDED_APPLE) && !defined(LINNET_N58_GUARDED_RECOVERY_SOURCE)
        boot_embedded_apple();
#endif
        return;
    }
#ifdef LINNET_N58_PUBLISH_DEVELOPMENT_RETURN
    extern const uint8_t ln_n58_start[],__image_end[];
    uint32_t source_bytes=(uint32_t)(__image_end-ln_n58_start);
    uint32_t source_crc=checksum(ln_n58_start,source_bytes);
    volatile uint32_t *saved=(volatile uint32_t *)(uintptr_t)0x09fff100u;
    volatile uint32_t *fallback=(volatile uint32_t *)(uintptr_t)0x09fff180u;
#ifdef LINNET_N58_GUARDED_RECOVERY_SOURCE
    if(guarded_force_shell||ln_n58_guarded_return_tag){
        unsigned tag=ln_n58_guarded_return_tag;
        bool returned=saved[0]==0x31524e4cu&&saved[1]==0x22000050u&&
            saved[2]==source_bytes&&saved[3]==source_crc&&
            saved[16]==LN_N58_RETURN_TAG&&saved[17]==10u&&saved[31]==1u;
        if(!guarded_force_shell&&!hold_error&&returned&&tag==LN_N58_RETURN_APPLE){
            guarded_hold=tag; /* The guarded runtime must independently recheck CLOSED. */
        }else{
            autoboot_status=guarded_force_shell?0x100u+guarded_reason:
                returned&&tag==LN_N58_RETURN_TAG?14u:15u;
            return;
        }
    }
#else
    /* The entry argument distinguishes a completed OS return from a cold
     * boot with retained DRAM. The fallback slot now holds the MMU return
     * certificate; it must never double as an autoboot-consumed flag. */
    if(ln_n58_guarded_return_tag){
        autoboot_status=ln_n58_guarded_return_tag==0x32524e4cu&&saved[0]==0x31524e4cu&&
            saved[1]==0x22000050u&&saved[2]==source_bytes&&saved[3]==source_crc&&
            saved[16]==0x32524e4cu&&saved[17]==10u&&saved[31]==1u?14u:15u;
        return;
    }
#endif
    for(unsigned n=0;n<32;n++)saved[n]=0;
    saved[0]=0x31524e4cu;saved[1]=0x22000050u;saved[2]=source_bytes;saved[3]=source_crc;
    for(unsigned n=0;n<32;n++)((volatile uint8_t *)(saved+4))[n]=build_id[n];
    fallback[0]=0x3142464eu;fallback[1]=0x22000050u;fallback[2]=source_bytes;
    fallback[3]=source_crc;
#ifdef LINNET_N58_GUARDED_RECOVERY_SOURCE
    fallback[4]=(uintptr_t)guarded_shell;
#else
    fallback[4]=(uintptr_t)boot_embedded_apple;
#endif
    fallback[5]=0;barrier();
#endif
    uint32_t bytes=(uint32_t)(ln_n58_embedded_runtime_end-ln_n58_embedded_runtime_start);
    autoboot_status=2;
#ifdef LINNET_N58_COMPRESSED_RUNTIME
    extern uint32_t ln_n58_memory_unpack(const uint8_t *,unsigned,unsigned);
    if(bytes!=LINNET_N58_STORED_BYTES||checksum(ln_n58_embedded_runtime_start,bytes)!=LINNET_N58_STORED_CRC){
        ln_n58_trace(29,2);return;
    }
    unsigned stored=bytes;bytes=LINNET_N58_EMBEDDED_BYTES;
    ln_n58_trace(22,bytes);
    autoboot_copy_status=ln_n58_memory_unpack(ln_n58_embedded_runtime_start,stored,bytes);
#else
    if(bytes!=LINNET_N58_EMBEDDED_BYTES){ln_n58_trace(29,2);return;}
    ln_n58_trace(22,bytes);
    autoboot_copy_status=ln_n58_memory_copy(0,ln_n58_embedded_runtime_start,bytes);
#endif
    ln_n58_trace(23,autoboot_copy_status);
    if(autoboot_copy_status!=1)return;
    autoboot_status=3;
    ln_n58_trace(24,0);
    uint32_t actual_crc=checksum((const uint8_t *)(uintptr_t)0x08000000u,bytes);
    if(actual_crc!=LINNET_N58_EMBEDDED_CRC){ln_n58_trace(28,actual_crc);return;}
    ln_n58_trace(24,actual_crc);
    autoboot_status=4;
    USB(0x804)|=2u;USB(0x18)=0;ln_n58_trace_usb(25,0);
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(27,1);return;}
    USB(0x10)=1;
    if(!wait(&USB(0x10),1,0)){ln_n58_trace_usb(27,2);return;}
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(27,3);return;}
    ln_n58_trace_usb(26,0);
    barrier();uint32_t zero=0;
    __asm__ volatile("mcr p15,0,%0,c7,c5,0\n\tmcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
    autoboot_status=6;
#ifdef LINNET_N58_GUARDED_RECOVERY_SOURCE
    ((void (*)(unsigned,uintptr_t,uintptr_t))(uintptr_t)0x08000000u)(
        guarded_hold,(uintptr_t)boot_embedded_apple,(uintptr_t)guarded_shell);
#else
    ((void (*)(void))(uintptr_t)0x08000000u)();
#endif
    autoboot_status=5;
}
#endif
static void receive_setup(void){
    OUT(0x14)=(uint32_t)(uintptr_t)setup_bytes;
    OUT(0x10)=(1u<<29)|(1u<<19)|64u;
    barrier();OUT(0)|=ENABLE|CNAK;
}
#ifdef LINNET_N58_RAW_READOUT_V2
static void readout_packet(void){
    unsigned bytes=readout_remaining>64u?64u:readout_remaining;
    for(unsigned n=0;n<bytes;n++)response[n]=readout_cursor[n];
    readout_cursor+=bytes;readout_remaining-=bytes;
    IN(0x14)=(uint32_t)(uintptr_t)response;
    IN(0x10)=(1u<<19)|bytes;
    barrier();IN(0)|=ENABLE|CNAK;
}
static bool readout_next(unsigned outgoing){
    if((outgoing&1u)||!readout_remaining){readout_cancel();return false;}
    readout_packet();return true;
}
static void reply_readout(const uint8_t *data,unsigned bytes){
    receive_setup();readout_cursor=data;readout_remaining=bytes;readout_packet();
}
#endif
static void reply(const uint8_t *data,uint16_t size,uint16_t requested){
    receive_setup();
    if(size>requested)size=requested;
    if(data!=response)for(unsigned i=0;i<size;i++)response[i]=data[i];
    IN(0x14)=(uint32_t)(uintptr_t)response;
    IN(0x10)=(1u<<19)|size;
    barrier();IN(0)|=ENABLE|CNAK;
}
static void usb_reset(void){
#ifdef LINNET_N58_RAW_READOUT_V2
    readout_cancel();
#endif
    resets++;configured=0;restart_pending=handoff_pending=nand_layout_handoff=apple_payload_handoff=false;upload_size=upload_written=0;
#ifdef LINNET_N58_CAN_ENTER_SDRAM
    sdram_pending=false;memory_image_bytes=0;
#endif
#ifdef LINNET_N58_APPLE_HANDOFF
    apple_jump_pending=false;
#endif
    USB(0x800)&=~0x7f0u;
    IN(8)=UINT32_MAX;OUT(8)=UINT32_MAX;
    IN(0)=ACTIVE|SNAK;OUT(0)=ACTIVE|SNAK;
    receive_setup();
}
static void setup(void){
#ifdef LINNET_N58_RAW_READOUT_V2
    readout_cancel();
#endif
    uint8_t type=setup_bytes[0],request=setup_bytes[1];
    uint16_t value=get16(setup_bytes+2),index=get16(setup_bytes+4),size=get16(setup_bytes+6);
    requests++;restart_pending=handoff_pending=false;
#ifdef LINNET_N58_BOOT_TRACE
    if(type==0x80&&request==6&&!descriptor_seen){ln_n58_trace_usb(43,value);descriptor_seen=true;}
#endif
#ifdef LINNET_N58_CAN_ENTER_SDRAM
    sdram_pending=false;
#endif
#ifdef LINNET_N58_APPLE_HANDOFF
    apple_jump_pending=false;
#endif
    if(IN(0)&ENABLE){
        IN(0)|=SNAK;
        if(!wait(&IN(0),1u<<17,1u<<17)){ln_n58_trace_usb(45,1);return;}
        IN(0)|=1u<<30;
        if(!wait(&IN(0),ENABLE,0)){ln_n58_trace_usb(45,2);return;}
        USB(0x10)=1u<<5;if(!wait(&USB(0x10),1u<<5,0)){ln_n58_trace_usb(45,3);return;}
    }
    IN(0)&=~STALL;OUT(0)&=~STALL;
    for(unsigned i=0;i<sizeof(response);i++)response[i]=0;
    if(type==0x80&&request==6){
        const uint8_t *p=0;
        switch(value>>8){
        case 1:p=device;break;
        case 2:p=config;reply(p,sizeof(config),size);return;
        case 3:
            switch(value&255){case 0:p=language;break;case 1:p=manufacturer;break;case 2:p=product;break;}
            break;
        }
        if(p){reply(p,p[0],size);return;}
    }else if(type==0&&request==5&&value<128&&!size){
        USB(0x800)=(USB(0x800)&~0x7f0u)|((uint32_t)value<<4);reply(0,0,0);return;
    }else if(type==0&&request==9&&value<=1&&!size){
        configured=value;reply(0,0,0);return;
    }else if(type==0x80&&request==8&&size==1){
        response[0]=(uint8_t)configured;reply(response,1,size);return;
    }else if((type==0x80||type==0x81||type==0x82)&&request==0&&size==2){
        reply(response,2,size);return;
    }else if(type==0x81&&request==10&&size==1){
        reply(response,1,size);return;
    }else if(type==0x21&&request==11&&!size&&!value&&!index){
        reply(0,0,0);return;
    }else if(type==0xa1&&request==5&&size==1){
        response[0]=2;reply(response,1,size);return;
    }else if(type==0xa1&&request==3&&size==6){
        response[4]=2;reply(response,6,size);return;
#ifdef LINNET_N58_BOOT_TRACE
    }else if(type==0xc0&&request==0x89&&index==0x4c4e&&value<8&&size==64){
        ln_n58_trace_read(value,response);reply(response,64,size);return;
#endif
    }else if(type==0xc0&&request==0x50&&size==64){
        static const uint8_t magic[]={'L','N','N','4','M','O','N','1'};
        for(unsigned i=0;i<8;i++)response[i]=magic[i];
        uint32_t cpuid;__asm__ volatile("mrc p15,0,%0,c0,c0,0":"=r"(cpuid));
        put32(response+8,1);put32(response+12,1285);put32(response+16,cpuid);
        put32(response+20,(uint32_t)value|((uint32_t)index<<16));
        for(unsigned i=0;i<32;i++)response[24+i]=build_id[i];
        put32(response+56,requests);put32(response+60,resets);
        reply(response,64,size);return;
#ifndef LINNET_N58_MINIMAL_RECOVERY
    }else if(type==0xc0&&request==0x51&&!index&&size&&size<=64&&value<=65536u-size){
        const volatile uint8_t *rom=(const volatile uint8_t *)(uintptr_t)(0x20000000u+value);
        for(unsigned i=0;i<size;i++)response[i]=rom[i];
        reply(response,size,size);return;
#endif
#ifdef LINNET_N58_NATIVE_PLATFORM_INFO
    }else if(type==0xc0&&request==0x8b&&!index&&!value&&size==64){
        ln_n58_native_platform_probe(response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_NATIVE_IRQ_INFO
    }else if(type==0xc0&&request==0x92&&!index&&!value&&size==64){
        ln_n58_native_irq_probe(response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_NATIVE_TIMER
    }else if(type==0xc0&&request==0x8d&&index==0x4c4e&&value<=1&&size==64){
        if(value)ln_s5l8720_time_init();
        ln_s5l8720_time_snapshot(response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_NATIVE_PANEL
    }else if(type==0xc0&&request==0x8e&&index==0x4c4e&&size==64&&
#ifdef LINNET_N58_NATIVE_DISPLAY
#ifdef LINNET_N58_NATIVE_BOOT_SCREENS
             value<=9){
#else
             value<=6){
#endif
#else
             value<=4){
#endif
        if((value==1||value==5)&&board_active())goto stall;
        ln_n58_native_panel_probe(value,response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_NATIVE_I2C
    }else if(type==0xc0&&request==0x8f&&size==64){
        ln_n58_native_i2c_probe(value,index,response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_NATIVE_MOTION
    }else if(type==0xc0&&request==0x90&&index==0x4c4e&&value<=2&&size==64){
        ln_n58_native_motion_probe(value,response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_NATIVE_BOARD
    }else if(type==0xc0&&request==0x91&&index==0x4c4e&&value<=3&&size==64){
        ln_n58_native_board_probe(value,response);reply(response,64,size);return;
#endif
#ifndef LINNET_N58_MINIMAL_RECOVERY
    }else if(type==0xc0&&request==0x52&&!index&&size==64&&value==1){
        ln_n58_usb_hardware_snapshot(response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x52&&!index&&size==64&&value==0){
        static const uint32_t registers[]={0x3c500000,0x3c500004,0x3c500020,0x3c500040,
            0x3c500048,0x3c50004c,0x3c50006c,0x3cf00004,
            0x3cf00024,0x3cf00044,0x3cf00064,0x3cf00084,
            0x3cf000a4,0x3cf000c4,0x3cf00144,0x3cf00164};
        for(unsigned i=0;i<16;i++)put32(response+4*i,REG(registers[i]));
        reply(response,64,size);return;
#endif
    }else if(type==0xc0&&request==0x7d&&!index&&!value&&size==64){
        static const uint8_t magic[]={'L','N','N','4','E','X','E','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        uint32_t pc,sp,control;
        __asm__ volatile("mov %0,pc":"=r"(pc));
        __asm__ volatile("mov %0,sp":"=r"(sp));
        __asm__ volatile("mrc p15,0,%0,c1,c0,0":"=r"(control));
        put32(response+8,pc);put32(response+12,sp);
        put32(response+16,(uint32_t)(uintptr_t)response);
        put32(response+20,(uint32_t)(uintptr_t)setup_bytes);
        put32(response+24,(uint32_t)(uintptr_t)stage);put32(response+28,control);
        reply(response,64,size);return;
#ifdef LINNET_N58_EMBEDDED_SDRAM
    }else if(type==0xc0&&request==0x7b&&!index&&!value&&size==64){
        static const uint8_t magic[]={'L','N','N','4','A','U','T','1'};
        static const uint8_t runtime_build[32]=LINNET_N58_EMBEDDED_BUILD;
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        put32(response+8,autoboot_status);put32(response+12,0x08000000);
        put32(response+16,LINNET_N58_EMBEDDED_BYTES);put32(response+20,autoboot_copy_status);
        put32(response+24,LINNET_N58_EMBEDDED_CRC);put32(response+28,autoboot_memory_status);
        for(unsigned n=0;n<32;n++)response[32+n]=runtime_build[n];
        reply(response,64,size);return;
#endif
#ifndef LINNET_N58_APPLE_HANDOFF
#if defined(LINNET_N58_NATIVE_PANEL) && defined(LINNET_N58_COMPACT_LOADER)
    }else if(type==0xc0&&request==0x70&&!index&&size==64&&value<=1&&!ln_n58_panel_active()){
        ln_n58_lcd_probe(response,value==1);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x73&&!index&&size==64&&value>=0x0a&&value<=0x0f&&!ln_n58_panel_active()){
        ln_n58_lcd_status(response,value);reply(response,64,size);return;
#endif
#ifndef LINNET_N58_COMPACT_LOADER
    }else if(type==0xc0&&request==0x70&&!index&&size==64&&value<=1){
        ln_n58_lcd_probe(response,value==1);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x71&&!index&&size==64&&value<4){
        for(unsigned group=0;group<15;group++)
            put32(response+4*group,REG(0x3cf00000u+group*32u+value*4u));
        put32(response+60,15);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x72&&size==64&&value<256){
        ln_n58_i2c_probe(index>>8,value,index&255u,response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x73&&!index&&size==64&&value>=0x0a&&value<=0x0f){
        ln_n58_lcd_status(response,value);reply(response,64,size);return;
#endif
#if !defined(LINNET_N58_GUARDED_RECOVERY_SOURCE) && (!defined(LINNET_N58_MINIMAL_RECOVERY) || defined(LINNET_N58_AUTONOMOUS_RUNTIME))
    }else if(type==0xc0&&request==0x74&&!index&&value<=2&&size==64){
        /* S5L8720 MIU differs from the Classic; read configuration only.
         * No SDRAM access, training, command, or clock/rail changes. */
        static const uint16_t offsets[]={0,8,0x100,0x104,0x108,0x10c,0x110,0x114,
            0x118,0x11c,0x120,0x124,0x140,0x144,0x148,0x150};
        static const uint16_t clocks[]={0,4,8,12,16,20,0x20,0x24,0x28,0x40,0x44,0x48,0x4c,0x58,0x68,0x6c};
        static const uint32_t pads[]={0x3cf00380,0x3cf00384,0x3cf00388,0x3d100008,
            0x3c50003c,0x3c500010,0x3c500014,0x3d70014c};
        for(unsigned n=0;n<16;n++)put32(response+4*n,
            REG(value==2?pads[n&7u]:value?0x3c500000u+clocks[n]:0x3d700000u+offsets[n]));
        reply(response,64,size);return;
#endif
#ifndef LINNET_N58_AUTONOMOUS_RUNTIME
    }else if(type==0xc0&&request==0x75&&!index&&value==0x4c4e&&size==64&&!board_active()){
#ifdef LINNET_N58_CAN_ENTER_SDRAM
        memory_image_bytes=0;
#endif
        ln_n58_memory_prepare(response);reply(response,64,size);return;
#endif
#ifndef LINNET_N58_COMPACT_LOADER
    }else if(type==0xc0&&request==0x76&&index==0x4c4e&&value<=6&&size==64){
        ln_n58_lcd_pattern(value,response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x77&&index==0x4c4e&&value<=3&&size==64){
        ln_n58_backlight_probe(value,response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x7e&&index==0x4c4e&&value<=7&&size==64){
        ln_n58_i2c_prepare(value,response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x7f&&index==0x4c4e&&value<=3&&size==64){
        ln_n58_motion_probe(value,response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_SDRAM_RUNTIME
    }else if(type==0xc0&&(request==0x81||request==0x82)&&size==64){
        uint32_t token=(uint32_t)value|((uint32_t)index<<16);
        if(request==0x81&&!metadata_session&&token)metadata_session=token;
        static const uint8_t magic[]={'L','N','N','4','S','E','S','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        bool admitted=token&&token==metadata_session;
        put32(response+8,admitted?1:64);put32(response+12,admitted?token:0);
        reply(response,64,size);return;
#ifndef LINNET_N58_NO_METADATA
    }else if(type==0xc0&&request==0x80&&size==64&&!(index&4u)&&!board_active()){
        unsigned spare=(index&8u)?218:128;
        unsigned row=(uint32_t)value|((uint32_t)(index>>4)<<16);
        ln_n58_nand_metadata(index&3u,row,spare,response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x83&&size==64&&!board_active()){
        unsigned spare=(index&8u)?218:128,parity=(index&4u)?26:13;
        unsigned row=(uint32_t)value|((uint32_t)(index>>4)<<16);
        ln_n58_nand_metadata_corrected(index&3u,row,spare,parity,response);reply(response,64,size);return;
#endif
    }else if(type==0xc0&&request==0x84&&!index&&size==64){
#ifdef LINNET_N58_FILESYSTEM_AUTOBOOT
        if(value==0x4c4e||value==0x4e4c)ln_n58_filesystem_abort();
#endif
        if(value==0x4c4e&&!peripherals_active())ln_n58_volume_begin();
        else if(value==0x4e4c)ln_n58_volume_abort();
        else if(value)goto stall;
        ln_n58_volume_status(response);reply(response,64,size);return;
#ifndef LINNET_N58_AUTONOMOUS_RUNTIME
    }else if(type==0xc0&&request==0x85&&index==0x4c4e&&value&&value<=8&&size==64&&!peripherals_active()){
        for(unsigned n=0;n<value;n++)ln_n58_volume_poll();
        ln_n58_volume_status(response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x86&&size==64&&!peripherals_active()){
        uint32_t lpn=(uint32_t)value|((uint32_t)index<<16),status=64;
        upload_size=upload_written=0;
        if(lpn<0x20000000u)for(unsigned n=0;n<8;n++){
            status=ln_n58_volume_read512((lpn<<3)+n,stage+n*512);
            if(status!=1)break;
        }
        if(status==1)upload_written=4096;
        static const uint8_t magic[]={'L','N','N','4','V','I','O','1'};
        for(unsigned n=0;n<8;n++)response[n]=magic[n];
        put32(response+8,status);put32(response+12,lpn);put32(response+16,upload_written);
        put32(response+20,status==1?checksum(stage,4096):0);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x87&&size==64){
        ln_n58_volume_lookup((uint32_t)value|((uint32_t)index<<16),response);reply(response,64,size);return;
#endif
#ifdef LINNET_N58_FILESYSTEM_AUTOBOOT
    }else if(type==0xc0&&request==0x88&&!value&&!index&&size==64){
        ln_n58_filesystem_status(response);reply(response,64,size);return;
#ifdef LINNET_N58_NATIVE_IMAGE_READER
    }else if(type==0xc0&&request==0x8a&&index==0x4c4e&&value<=3&&size==64&&!peripherals_active()){
        if(value&&!ln_n58_filesystem_image_request(value))goto stall;
        ln_n58_filesystem_image_status(response);reply(response,64,size);return;
#endif
#endif
#endif
    }else if(type==0xc0&&request==0x78&&size&&size<=64&&
             ln_n58_memory_read((uint32_t)value|((uint32_t)index<<16),response,size)){
        reply(response,size,size);return;
#ifndef LINNET_N58_AUTONOMOUS_RUNTIME
    }else if(type==0xc0&&request==0x79&&size==8&&upload_size&&upload_written==upload_size){
        uint32_t offset=(uint32_t)value|((uint32_t)index<<16);
        uint32_t status=ln_n58_memory_copy(offset,stage,upload_size);
#ifdef LINNET_N58_CAN_ENTER_SDRAM
        if(offset<65536)memory_image_bytes=0;
        if(!offset&&status==1)memory_image_bytes=upload_size;
#endif
        put32(response,status);put32(response+4,status==1?upload_size:0);
        upload_size=upload_written=0;reply(response,8,size);return;
#endif
#ifndef LINNET_N58_MINIMAL_RECOVERY
    }else if(type==0xc0&&request==0x7a&&size==8&&value<512){
#ifdef LINNET_N58_CAN_ENTER_SDRAM
        if(!value)memory_image_bytes=0;
#endif
        uint32_t status=ln_n58_memory_fill(value,index);
        put32(response,status);put32(response+4,status==1?65536:0);reply(response,8,size);return;
#endif
#ifdef LINNET_N58_CAN_ENTER_SDRAM
    }else if(type==0x40&&request==0x7c&&!size&&!board_active()&&memory_image_bytes&&
             ln_n58_memory_available()&&checksum((const uint8_t *)(uintptr_t)0x08000000u,memory_image_bytes)==
             ((uint32_t)value|((uint32_t)index<<16))){
        handoff_pending=sdram_pending=true;reply(0,0,0);return;
#endif
#endif
    }else if(type==0x40&&request==0x53&&value==0x4c4e&&!index&&!size){
        restart_pending=true;reply(0,0,0);return;
    }else if(type==0x40&&request==0x54&&!size&&!index&&value&&value<=0xffb0){
        upload_size=value;upload_written=0;reply(0,0,0);return;
    }else if(type==0xc0&&request==0x56&&!index&&size&&
#ifdef LINNET_N58_RAW_READOUT_V2
             readout_abi[0]==0x344e4e4cu&&readout_abi[1]==0x31424452u&&
             readout_abi[2]==1u&&size<=readout_abi[3]&&
#else
             size<=64&&
#endif
             value<=upload_written&&size<=upload_written-value){
#ifdef LINNET_N58_RAW_READOUT_V2
        reply_readout(stage+value,size);return;
#else
        reply(stage+value,size,size);return;
#endif
    }else if(type==0x40&&request==0x57&&!size&&upload_size&&upload_written==upload_size&&
             !board_active()&&
             checksum(stage,upload_size)==((uint32_t)value|((uint32_t)index<<16))){
        handoff_pending=true;nand_layout_handoff=apple_payload_handoff=false;reply(0,0,0);return;
#ifndef LINNET_N58_MINIMAL_RECOVERY
    }else if(type==0xc0&&request==0x58&&!value&&!index&&size==64){
        ln_n58_nand_identify(response);reply(response,64,size);return;
#endif
    }else if(type==0x40&&request==0x5a&&!size&&upload_size&&upload_written<upload_size){
        uint32_t word=(uint32_t)value|((uint32_t)index<<16);
        for(unsigned n=0;n<4&&upload_written<upload_size;n++)stage[upload_written++]=(uint8_t)(word>>(8*n));
        reply(0,0,0);return;
#ifndef LINNET_N58_MINIMAL_RECOVERY
    }else if(type==0xc0&&request==0x5b&&size==4&&index<4&&value<256){
        upload_size=0;upload_written=0;
        for(unsigned n=0;n<1536;n++)stage[n]=0;
        uint32_t status=ln_n58_nand_boot_read(index,value,stage);
        if(status!=5&&status!=6)upload_written=1536;
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x5c&&size==4&&index<4&&value<256){
        upload_size=0;upload_written=0;
        for(unsigned n=0;n<4352;n++)stage[n]=0;
        uint32_t status=ln_n58_nand_raw_window(index,value,stage);
        if(status==1)upload_written=4352;
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x5d&&size==4&&index<64){
        unsigned bank=index&3u;
        uint32_t row=((uint32_t)(index>>2)<<16)|value;
        upload_size=upload_written=0;
        for(unsigned n=0;n<4608;n++)stage[n]=0;
        uint32_t status=ln_n58_nand_raw_window(bank,row,stage);
        if(status==1)upload_written=4352;
        put32(response,status);reply(response,4,size);return;

    }else if(type==0xc0&&request==0x5e&&!value&&!index&&size==4&&
             upload_size==512&&upload_written==512){
        uint32_t status=ln_n58_fmi_buffer_roundtrip(stage,stage+512);
        upload_size=0;upload_written=status==1?1024:0;
        put32(response,status);reply(response,4,size);return;
#endif
    }else if(type==0x40&&request==0x5f&&!size&&upload_size>=0x620&&
             !board_active()&&
             upload_written==upload_size&&stage[0]==0&&stage[1]==0&&
             stage[2]==0xa0&&stage[3]==0xe1&&
             checksum(stage,upload_size)==((uint32_t)value|((uint32_t)index<<16))){
        handoff_pending=nand_layout_handoff=true;apple_payload_handoff=false;reply(0,0,0);return;
    }else if(type==0x40&&request==0x60&&!size&&upload_size>=32&&upload_size<=0x5000&&
             !board_active()&&
             upload_written==upload_size&&
             checksum(stage,upload_size)==((uint32_t)value|((uint32_t)index<<16))){
        handoff_pending=apple_payload_handoff=true;nand_layout_handoff=false;reply(0,0,0);return;
#ifdef LINNET_N58_APPLE_HANDOFF
    }else if(type==0xc0&&request==0x61&&!value&&!index&&size==4){
        put32(response,ln_n58_apple_handoff_status);reply(response,4,size);return;
    }else if(type==0x40&&request==0x62&&value==0x4c4e&&!index&&!size&&
             !board_active()&&ln_n58_apple_handoff_ready()){
        apple_jump_pending=true;reply(0,0,0);return;
    }else if(type==0xc0&&request==0x6c&&!value&&!index&&size==4){
        put32(response,ln_n58_apple_handoff_bank);reply(response,4,size);return;
#endif
#ifdef LINNET_N58_BOOT_SOURCE_PREFLIGHT
    #if defined(LINNET_N58_INITIAL_CLOSED_CLEANUP) || defined(LINNET_N58_RESTORED_APPLE_CLEANUP)
    }else if(type==0xc0&&request==0xc7&&size==4&&!index&&value>=1&&value<=3&&upload_size==32&&upload_written==32&&!board_active()){
        extern uint32_t ln_n58_boot_cleanup_begin(unsigned,const uint8_t *);
        uint32_t status=ln_n58_boot_cleanup_begin(value,stage);upload_size=upload_written=0;
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0xc8&&!value&&!index&&size==64){
        extern void ln_n58_boot_cleanup_status(uint8_t out[64]);
        ln_n58_boot_cleanup_status(response);reply(response,64,size);return;
    #endif
    }else if(type==0xc0&&request==0xbd&&size==64&&index<256&&!board_active()){
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
        extern bool ln_n58_boot_prefix_active(void);
        if(ln_n58_boot_prefix_active())goto stall;
#endif
        extern void ln_n58_boot_source_preflight(unsigned,unsigned,unsigned,uint8_t out[64]);
        unsigned target=index&3u,source=(index>>2)&3u;
        uint32_t row=((uint32_t)(index>>4)<<16)|value;
        ln_n58_boot_source_preflight(source,target,row,response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0xbe&&size==64&&!value&&!index&&!board_active()){
        extern void ln_n58_boot_source_poll(uint8_t out[64]);
        ln_n58_boot_source_poll(response);reply(response,64,size);return;
#ifdef LINNET_N58_BOOT_PREFIX_PREPARE
    }else if(type==0xc0&&request==0xbf&&size==4&&!value&&!index&&upload_size==32&&upload_written==32&&!board_active()){
        extern uint32_t ln_n58_boot_prefix_begin(const uint8_t expected[32]);
        uint32_t status=ln_n58_boot_prefix_begin(stage);upload_size=upload_written=0;
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0xc0&&size==4&&!index&&value<128&&!board_active()){
        extern uint32_t ln_n58_boot_prefix_page(unsigned);
        put32(response,ln_n58_boot_prefix_page(value));reply(response,4,size);return;
    }else if(type==0xc0&&request==0xc1&&size==64&&!value&&!index){
        extern void ln_n58_boot_prefix_status(uint8_t out[64]);
        ln_n58_boot_prefix_status(response);reply(response,64,size);return;
#endif
#elif defined(LINNET_N58_BOOT_BACKUP)
    }else if(type==0xc0&&request==0x63&&size==4&&index<64){
        unsigned bank=index&3u;
        uint32_t row=((uint32_t)(index>>2)<<16)|value;
        uint32_t status=ln_n58_backup_admit(bank,row);
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x64&&size==4&&index<4&&value<128&&
             upload_size==1614&&upload_written==1614){
        uint32_t status=ln_n58_backup_program(index,value,stage);
        upload_size=upload_written=0;put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x65&&size==4&&!value&&index<4){
        uint32_t status=ln_n58_backup_erase(index);
        put32(response,status);reply(response,4,size);return;
#endif
#ifdef LINNET_N58_BOOT_INSTALL
#ifdef LINNET_N58_BOOT_PREFIX_RESTORE
    }else if(type==0xc0&&request==0xc2&&size==4&&!index&&value<128&&!board_active()){
        extern uint32_t ln_n58_boot_restore_preview(unsigned,uint8_t out[4352]);
        uint32_t status=ln_n58_boot_restore_preview(value,stage);
        /* Readback is available, but no executable upload is armed. */
        upload_size=0;upload_written=status==1?4352u:0u;
        put32(response,status);reply(response,4,size);return;
#endif
    }else if(type==0xc0&&request==0x66&&size==4&&!value&&!index&&upload_size&&upload_size==upload_written){
        uint32_t status=ln_n58_boot_image_check(stage,upload_size);
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x67&&size==4&&index<64){
        unsigned bank=index&3u;uint32_t row=((uint32_t)(index>>2)<<16)|value;
        uint32_t status=ln_n58_boot_source_admit(bank,row);
        put32(response,status);reply(response,4,size);return;
#ifdef LINNET_N58_GUARDED_PRIMARY_REPLACE
    }else if(type==0xc0&&request==0xc6&&size==4&&index<64){
        unsigned bank=index&3u;uint32_t row=((uint32_t)(index>>2)<<16)|value;
        uint32_t status=ln_n58_boot_guarded_context(bank,row);
        put32(response,status);reply(response,4,size);return;
#endif
    }else if(type==0xc0&&request==0x68&&size==4&&!value&&!index&&upload_size&&upload_size==upload_written){
        uint32_t status=ln_n58_boot_begin_install(stage,upload_size);
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x69&&size==4&&!index&&value<128){
        uint32_t status=ln_n58_boot_transaction_page(value,stage);
        put32(response,status);reply(response,4,size);return;
    }else if(type==0xc0&&request==0x6a&&size==64&&!value&&!index){
        ln_n58_boot_transaction_status(response);reply(response,64,size);return;
    }else if(type==0xc0&&request==0x6b&&size==4&&!value&&!index){
        uint32_t status=ln_n58_boot_begin_restore();
        put32(response,status);reply(response,4,size);return;
#endif
    }
#if defined(LINNET_N58_SDRAM_RUNTIME) || defined(LINNET_N58_BOOT_PREFIX_PREPARE)
stall:
#endif
    IN(0)|=STALL;OUT(0)|=STALL;receive_setup();
}
static bool initialize(void){
    ln_n58_trace(40,0);
    REG(0x3c500048u)&=~4u;REG(0x3c50004cu)&=~8u;
    USB(0xe00)&=~3u;USB(0x804)|=2u;delay();
    REG(0x3c400000u)=0;
    REG(0x3c40001cu)=1;REG(0x3c400044u)=0xe3f;
    REG(0x3c400004u)=(REG(0x3c400004u)&~2u)|1u;
    REG(0x3c400008u)|=1u;delay();REG(0x3c400008u)&=~1u;delay();
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(44,1);return false;}
    USB(0x10)=1;
    if(!wait(&USB(0x10),1,0)){ln_n58_trace_usb(44,2);return false;}
    if(!wait(&USB(0x10),1u<<31,1u<<31)){ln_n58_trace_usb(44,3);return false;}
    ln_n58_trace_usb(41,0);
    USB(0x24)=0x100;USB(0x28)=(0x80u<<16)|0x100u;
    USB(0x10)=(1u<<4)|(1u<<5)|(16u<<6);
    if(!wait(&USB(0x10),0x30,0)){ln_n58_trace_usb(44,4);return false;}
    USB(0xc)=8u|(5u<<10);USB(8)=0x2a;
    USB(0x800)=4;USB(0x810)=9;USB(0x814)=9;USB(0x81c)=0x10001;
    USB(0x18)=(1u<<12)|(1u<<13)|(1u<<18)|(1u<<19);
    USB(0x14)=UINT32_MAX;usb_reset();USB(0x804)=2;delay();USB(0x804)=0;
    ln_n58_trace_usb(42,0);
    return true;
}
_Noreturn void ln_n58_monitor(void){
    ln_n58_trace_start();
#ifdef LINNET_N58_APPLE_HANDOFF
    ln_n58_apple_handoff();
#ifdef LINNET_N58_APPLE_AUTOBOOT
    if(ln_n58_apple_handoff_ready())ln_n58_apple_handoff_jump();
#endif
#endif
#ifdef LINNET_N58_EMBEDDED_SDRAM
    /* BootROM NAND startup need not leave the DWC clocks/PHY initialized.
     * Establish the same bounded, known USB state used by the fallback shell
     * before any autonomous handoff checks AHB idle or resets the core. Warm
     * RAM entry alone cannot qualify this startup ordering. */
    if(!initialize())reset_cpu();
    boot_embedded_runtime();
#if defined(LINNET_N58_EMBEDDED_APPLE) && !defined(LINNET_N58_GUARDED_RECOVERY_SOURCE)
    /* Failed runtime admission/copy/CRC can still return to authentic Apple.
     * An ambiguous Hold read remains observable in SRAM for recovery. */
    if(autoboot_status>=1&&autoboot_status<=5)boot_embedded_apple();
#endif
    failure=false; /* Preserve a usable SRAM fallback after a bounded failure. */
#endif
    if(!initialize())reset_cpu();
#ifdef LINNET_N58_VOLUME_AUTOBOOT
    ln_n58_volume_begin();
#endif
    for(;;){
        /* A bounded NAND wait may end without proving DMA completion. No
         * subsequent SETUP, upload or handoff may reuse those buffers. */
        if(!ln_n58_nand_dma_idle())reset_cpu();
        uint32_t status=USB(0x14);
        if(status&(1u<<12)){USB(0x14)=1u<<12;usb_reset();}
        if(status&(1u<<13)){USB(0x14)=1u<<13;receive_setup();}
        uint32_t incoming=IN(8),outgoing=OUT(8);
        IN(8)=incoming;OUT(8)=outgoing;
        if(outgoing&8u)setup();
        else if(outgoing&1u){
#ifdef LINNET_N58_RAW_READOUT_V2
            readout_cancel();
#endif
            receive_setup();
        }
        if((incoming&1u)&&!(outgoing&8u)){
#ifdef LINNET_N58_RAW_READOUT_V2
            if(!readout_next(outgoing)){
#endif
            if(restart_pending)reset_cpu();
            if(handoff_pending)enter_monitor();
#ifdef LINNET_N58_APPLE_HANDOFF
            if(apple_jump_pending){
                apple_jump_pending=false;ln_n58_apple_handoff_jump();
                if(!initialize())reset_cpu();
            }
#endif
            receive_setup();
#ifdef LINNET_N58_RAW_READOUT_V2
            }
#endif
        }
        if(failure)reset_cpu();
#ifdef LINNET_N58_NATIVE_PANEL
        ln_n58_native_panel_poll();
#endif
#ifdef LINNET_N58_NATIVE_MOTION
        ln_n58_native_motion_poll();
#endif
#ifdef LINNET_N58_VOLUME_AUTOBOOT
        /* One bounded NAND page between USB service passes. Reconstruction is
         * owned by the Nano and needs no host start/poll/map commands. */
        if(!peripherals_active())ln_n58_volume_poll();
#ifdef LINNET_N58_FILESYSTEM_AUTOBOOT
        if(!peripherals_active())ln_n58_filesystem_poll();
#ifdef LINNET_N58_DEVELOPMENT_BOOT
        ln_n58_filesystem_development_step();
#endif
#endif
#endif
    }
}
