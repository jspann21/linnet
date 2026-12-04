/* Linnet-owned native read adapter. NAND geometry, bank admission, BCH and
 * remaps come exclusively from the existing on-device mapper, never retail
 * capacity, serials, host tables or a substituted zero sector. */
#include "nand_read.h"
#include "memory_layout.h"
#include "hal/arm1176/state.h"
#include "targets/nano4g-n58s/bootstrap/volume_source.h"
extern bool ln_n58_memory_available(void);
extern void ln_n58_volume_begin(void);
extern void ln_n58_volume_abort(void);
extern void ln_n58_volume_poll(void);
extern void ln_n58_volume_status(uint8_t out[64]);
extern uint32_t ln_n58_volume_pages(void);
static struct ln_n58_reader_status state;
static uint32_t deadline,first_sector,requested;
static uint8_t *buffer;
static bool result_pending;
static uint8_t internal_mbr[512] __attribute__((aligned(32)));
static uint32_t word(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static bool environment(void){
    return ln_arm1176_runtime_ready()&&ln_n58_memory_available();
}
static void fail(uint32_t error){state.error=error;state.phase=LN_N58_READER_FAILED;}
static bool media_geometry(void){
    state.hardware_status=ln_n58_volume_read512(0,internal_mbr);
    if(state.hardware_status!=1||internal_mbr[510]!=0x55||internal_mbr[511]!=0xaa)return false;
    uint32_t pages=state.mapped_sectors/8u,selected=0,count=0,matches=0;
    for(unsigned n=0;n<4;n++){
        const uint8_t *p=internal_mbr+446+16*n;
        uint32_t first=word(p+8),size=word(p+12);
        if(!p[4]&&!first&&!size&&!p[0])continue;
        if(!p[4]||!first||!size||(p[0]&&p[0]!=0x80)||first>=pages||size>pages-first)return false;
        for(unsigned m=0;m<n;m++){
            const uint8_t *q=internal_mbr+446+16*m;
            uint32_t other=word(q+8),length=word(q+12);
            if(length&&first<other+length&&other<first+size)return false;
        }
        if(p[4]==0x0b||p[4]==0x0c){selected=first;count=size;matches++;}
    }
    if(matches!=1)return false;
    state.media_start=selected*8u;state.sectors=count*8u;return true;
}
bool ln_n58_reader_init(uint32_t now,uint32_t timeout_us){
    if(!timeout_us||timeout_us>1200000000u||result_pending||
       state.phase==LN_N58_READER_MAPPING||state.phase==LN_N58_READER_READING||
       state.epoch==UINT32_MAX)return false;
    if(!environment()){fail(LN_N58_READ_ENVIRONMENT);return false;}
    uint32_t epoch=state.epoch+1;
    state=(struct ln_n58_reader_status){.phase=LN_N58_READER_MAPPING,.epoch=epoch};
    buffer=0;requested=0;deadline=now+timeout_us;
    ln_n58_volume_begin();return true;
}
bool ln_n58_reader_start(uint64_t sector,uint32_t count,uint8_t *destination,
                         uint32_t now,uint32_t timeout_us){
    if(state.phase!=LN_N58_READER_READY||result_pending||!count||count>192||
       !timeout_us||timeout_us>30000000u||!destination||sector>=state.sectors||
       count>state.sectors-sector)return false;
    uintptr_t address=(uintptr_t)destination;
    uint32_t bytes=count*512u;
    if(address<LN_N58_RAM_START||address>=LN_N58_RAM_END||bytes>LN_N58_RAM_END-address||
       (address<LN_N58_FILESYSTEM_START+LN_N58_FILESYSTEM_BYTES&&address+bytes>LN_N58_ECC_START)||
       (address<LN_N58_USB_START+LN_N58_USB_BYTES&&address+bytes>LN_N58_USB_START)||
       (address<LN_N58_AUDIO_START+LN_N58_AUDIO_BYTES&&address+bytes>LN_N58_AUDIO_START)||
       (address<LN_N58_MMU_START+LN_N58_MMU_BYTES&&address+bytes>LN_N58_MMU_START)||
       (address<LN_N58_DISPLAY_START+LN_N58_DISPLAY_BYTES&&address+bytes>LN_N58_DISPLAY_START))return false;
    if(!environment()){fail(LN_N58_READ_ENVIRONMENT);return false;}
    first_sector=state.media_start+(uint32_t)sector;requested=count;buffer=destination;deadline=now+timeout_us;
    state.completed=state.error=state.hardware_status=0;state.phase=LN_N58_READER_READING;
    return true;
}
void ln_n58_reader_poll(uint32_t now){
    if(state.phase!=LN_N58_READER_MAPPING&&state.phase!=LN_N58_READER_READING)return;
    bool reading=state.phase==LN_N58_READER_READING;
    if((int32_t)(now-deadline)>=0){fail(LN_N58_READ_TIMEOUT);result_pending=reading;return;}
    if(!environment()){fail(LN_N58_READ_ENVIRONMENT);result_pending=reading;return;}
    if(!reading){
        if(state.mapped_sectors){
            if(!media_geometry()){fail(LN_N58_READ_GEOMETRY);return;}
            state.phase=LN_N58_READER_READY;return;
        }
        ln_n58_volume_poll();
        uint8_t raw[64];ln_n58_volume_status(raw);
        state.volume_phase=word(raw+8);state.volume_error=word(raw+12);
        state.chip_count=word(raw+16);state.hardware_status=word(raw+44);
        state.corrected_bits=word(raw+48);
        if(state.volume_phase==6){fail(LN_N58_READ_MAPPING);return;}
        if(state.volume_phase==5){
            uint32_t pages=ln_n58_volume_pages();
            if(!pages||pages>UINT32_MAX/8u){fail(LN_N58_READ_MAPPING);return;}
            state.mapped_sectors=pages*8u;
        }
        return;
    }
    /* A physical page is already decoded and checked in full. Copy the
     * requested part in this poll so LCD work cannot stall each cache hit. */
    uint32_t sector=first_sector+state.completed;
    uint32_t count=8u-(sector&7u);
    uint32_t remaining=requested-state.completed;
    if(count>remaining)count=remaining;
    uint32_t status=ln_n58_volume_read_page_slice(sector,count,buffer+state.completed*512u);
    state.hardware_status=status;
    if(status!=1){fail(LN_N58_READ_MEDIA);result_pending=true;return;}
    state.completed+=count;
    if(state.completed==requested){state.phase=LN_N58_READER_READY;result_pending=true;}
}
void ln_n58_reader_cancel(void){
    if(state.phase==LN_N58_READER_MAPPING){
        /* All NAND/ECC work is synchronous within one foreground poll.
         * At this boundary no DMA or mapper call remains on the stack. */
        ln_n58_volume_abort();state.phase=LN_N58_READER_OFF;
        state.error=LN_N58_READ_CANCELED;state.volume_phase=0;
        state.sectors=state.mapped_sectors=state.media_start=0;
        buffer=0;requested=0;result_pending=false;
        if(state.epoch!=UINT32_MAX)state.epoch++;
        return;
    }
    if(state.phase!=LN_N58_READER_READING)return;
    if(state.epoch!=UINT32_MAX)state.epoch++;
    state.error=LN_N58_READ_CANCELED;state.phase=LN_N58_READER_READY;result_pending=true;
}
bool ln_n58_reader_take(uint32_t *status,uint32_t *completed){
    if(!result_pending||!status||!completed)return false;
    *status=state.error;*completed=state.completed;result_pending=false;buffer=0;return true;
}
void ln_n58_reader_snapshot(struct ln_n58_reader_status *out){if(out)*out=state;}
