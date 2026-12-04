/* Development-only native settings admission. The existing STAT and Boot-BCH
 * formats are composed without a new persistent header. Exact bootstrap and
 * authenticated Apple artifact hashes bind this bounded backend. Ordinary
 * media writes and erasure remain unavailable. */
#include "boot_settings.h"
#ifdef LINNET_N58_BOOT_SETTINGS_CANDIDATE
#include "linnet_boot_settings.h"
#include "targets/nano4g-n58s/bootstrap/volume_boot.h"
#include "targets/nano4g-n58s/bootstrap/boot_page.h"
#include "services/state/store.h"
#include "boot/include/sha256.h"
#include "hal/api/display.h"
#include "targets/nano4g-n58s/motion.h"
extern uint32_t ln_n58_volume_source_epoch(void);
static struct {
    uint32_t phase,error,epoch,ce,page,reads,backup,candidates,transfer,invalid;
    uint32_t high[4],generation[4],length[4];
    uint32_t latest[4],selected[2],program_status,publications;
    uint8_t records[4][512],raw[4352],logical[1536],ids[64];
    struct ln_sha256 hash;
    struct ln_state_store store;
    bool blank[4],owned[4],primary;
} settings;
static const uint8_t primary_hash[32]=LINNET_SETTINGS_PRIMARY_BLOCK_HASH;
static const uint8_t apple_hash[32]=LINNET_SETTINGS_APPLE_BLOCK_HASH;
static bool same(const uint8_t *a,const uint8_t *b,unsigned n){for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return false;return true;}
static bool fill(const uint8_t *p,unsigned n,uint8_t v){for(unsigned i=0;i<n;i++)if(p[i]!=v)return false;return true;}
static void fail(unsigned error){settings.error=error;settings.phase=4;}
void ln_n58_boot_settings_poll(void){
    if(settings.phase>=3)return;
    struct ln_n58_accel_state motion;ln_n58_accel_snapshot(&motion);
    if(ln_display_busy()||(motion.phase>=LN_N58_ACCEL_X&&motion.phase<=LN_N58_ACCEL_CHECK))return;
    if(!settings.phase){
        uint32_t epoch=ln_n58_volume_source_epoch();if(!epoch)return;
        if(!ln_n58_volume_boot_admit(epoch,settings.ids)){fail(1);return;}
        settings.epoch=epoch;settings.phase=1;ln_sha256_init(&settings.hash);
        for(unsigned n=0;n<4;n++)settings.blank[n]=settings.owned[n]=true;
        return;
    }
    if(settings.epoch!=ln_n58_volume_source_epoch()){fail(2);return;}
    if(settings.phase==2){
        if(!ln_n58_volume_boot_transfer(settings.epoch)){fail(3);return;}
        settings.transfer=1;settings.phase=3;return;
    }
    unsigned ce=settings.ce,page=settings.page;
    if(!ln_n58_volume_boot_read(settings.epoch,ce,page,settings.raw)){fail(4);return;}
    settings.reads+=2;
    ln_sha256_update(&settings.hash,settings.raw,LINNET_SETTINGS_PHYSICAL_BYTES);
    if(!fill(settings.raw,LINNET_SETTINGS_PHYSICAL_BYTES,255)){
        settings.blank[ce]=false;settings.high[ce]=page+1;
        int bits=ln_n58_boot_page_decode(settings.raw,LINNET_SETTINGS_PHYSICAL_BYTES,false,settings.logical);
        uint32_t generation=0,length=0;
        if(bits!=0||!fill(settings.logical+512,1024,0)||
           !ln_state_decode(settings.logical,&generation,&length)){
            settings.owned[ce]=false;
        }else if(generation==settings.generation[ce]){
            if(!same(settings.logical,settings.records[ce],512)){fail(5);return;}
        }else if(generation>settings.generation[ce]){
            settings.generation[ce]=generation;settings.length[ce]=length;
            settings.latest[ce]=page;
            for(unsigned n=0;n<512;n++)settings.records[ce][n]=settings.logical[n];
        }
    }
    if(++settings.page<128)return;
    uint8_t hash[32];ln_sha256_finish(&settings.hash,hash);
    if(!ce){if(!same(hash,primary_hash,32)){fail(6);return;}settings.primary=true;}
    else if(same(hash,apple_hash,32))settings.backup|=1u<<ce;
    else if(settings.blank[ce]||settings.owned[ce])settings.candidates|=1u<<ce;
    else settings.invalid|=1u<<ce;
    settings.page=0;
    if(++settings.ce<4){ln_sha256_init(&settings.hash);return;}
    unsigned count=0;for(unsigned n=1;n<4;n++)if(settings.candidates&(1u<<n))count++;
    if(!settings.primary||!settings.backup){fail(7);return;}
#ifdef LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE
    if(count!=2){
        /* A torn destination cannot hide the other CE's previously committed
         * snapshot. Recover it read-only; unidentified nonblank space never
         * becomes writable through this path. No empty-store fabrication. */
        unsigned valid=0,other=0;
        for(unsigned n=1;n<4;n++)if(!(settings.backup&(1u<<n))){other|=1u<<n;if(settings.generation[n])valid++;}
        if(!valid||(other!=6u&&other!=10u&&other!=12u)){fail(7);return;}
        settings.candidates=other;
    }
#else
    if(count!=2){fail(7);return;}
#endif
    /* Admission and the exact controller-buffer transfer must finish before
     * any separately compiled publication owner can be armed. No erasure. */
    settings.phase=2;
}
void ln_n58_boot_settings_status(uint32_t out[14]){
    if(!out)return;
    const uint32_t v[]={settings.phase,settings.error,settings.epoch,settings.ce,settings.page,
        settings.reads,settings.primary,settings.backup,settings.candidates,settings.transfer,
        settings.invalid,settings.store.generation,settings.program_status,ln_n58_volume_boot_unsafe()};
    for(unsigned n=0;n<14;n++)out[n]=v[n];
}
#else
void ln_n58_boot_settings_poll(void){}
void ln_n58_boot_settings_status(uint32_t out[14]){if(out)for(unsigned n=0;n<14;n++)out[n]=0;}
#endif
#ifdef LINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE
static int state_read(void *context,uint32_t copy,uint8_t out[512]){
    if(context!=&settings||copy>1u||settings.epoch!=ln_n58_volume_source_epoch()||ln_n58_volume_boot_unsafe())return 0;
    unsigned ce=settings.selected[copy];
    if(!settings.generation[ce]){
        /* Logical empty exists only after the complete domain was proven FF.
         * A torn/unknown copy is invalid, allowing the other valid copy to win. */
        for(unsigned n=0;n<512;n++)out[n]=settings.blank[ce]?0:255;
        return 1;
    }
    if(!ln_n58_volume_boot_read(settings.epoch,ce,settings.latest[ce],settings.raw))return 0;
    if(ln_n58_boot_page_decode(settings.raw,LINNET_SETTINGS_PHYSICAL_BYTES,true,settings.logical)<0||
       !fill(settings.logical+512,1024,0)||!same(settings.logical,settings.records[ce],512))return 0;
    for(unsigned n=0;n<512;n++)out[n]=settings.logical[n];return 1;
}
static int state_write(void *context,uint32_t copy,const uint8_t record[512]){
    if(context!=&settings||copy>1u||settings.phase!=5u||settings.invalid||
       !ln_n58_volume_boot_idle(settings.epoch,&settings))return 0;
    unsigned ce=settings.selected[copy],source=settings.store.active;
    if(copy==source||settings.high[ce]>=128u)return 0;
    /* Re-read the previous acknowledged snapshot from the OTHER CE before
     * touching a new target. RAM state alone cannot prove its persistence. */
    uint8_t previous[512];
    if(!state_read(&settings,source,previous))return 0;
    unsigned source_ce=settings.selected[source];
    if(settings.store.generation&&(!settings.generation[source_ce]||
       !same(previous,settings.records[source_ce],512)))return 0;
    uint32_t generation,length;
    if(!ln_state_decode(record,&generation,&length)||settings.store.generation==UINT32_MAX||
       generation!=settings.store.generation+1u)return 0;
    unsigned page=settings.high[ce]++; /* Consumed before the first possible command. */
    settings.program_status=ln_n58_volume_boot_program(settings.epoch,&settings,ce,page,record);
    if(settings.program_status!=1u){settings.phase=6;return 0;}
    settings.generation[ce]=generation;settings.length[ce]=length;settings.latest[ce]=page;settings.blank[ce]=false;
    for(unsigned n=0;n<512;n++)settings.records[ce][n]=record[n];
    return 1;
}
static int state_flush(void *context){return context==&settings&&ln_n58_volume_boot_idle(settings.epoch,&settings);}
bool ln_n58_boot_settings_arm(void){
    if(settings.phase!=3u||!settings.transfer||!settings.primary||!settings.backup||settings.error)return false;
    uint8_t ids[64];
    if(!ln_n58_volume_boot_admit(settings.epoch,ids)||!same(ids,settings.ids,64)||
       !ln_n58_volume_boot_transfer(settings.epoch))return false;
    unsigned count=0;
    for(unsigned ce=1;ce<4;ce++)if(settings.candidates&(1u<<ce)){
        if(count>=2)return false;settings.selected[count++]=ce;
    }
    if(count!=2)return false;
    struct ln_state_io io={.context=&settings,.read=state_read,.write=state_write,.flush=state_flush};
    if(ln_state_open(&settings.store,&io)<0)return false;
    if(!settings.invalid&&!ln_n58_volume_boot_arm(settings.epoch,settings.candidates,&settings))return false;
    settings.phase=settings.invalid?6u:5u;return true;
}
bool ln_n58_boot_settings_available(void){
    return (settings.phase==5u||settings.phase==6u)&&settings.store.ready&&
        settings.epoch==ln_n58_volume_source_epoch()&&!ln_n58_volume_boot_unsafe();
}
bool ln_n58_boot_settings_interrupt(void){
    return settings.phase==5u&&ln_n58_volume_boot_interrupt(settings.epoch,&settings);
}
int ln_n58_boot_settings(bool write,uint8_t *data,uint32_t *length){
    if(!data||!length||!ln_n58_boot_settings_available())return 0;
    if(write){
        if(settings.phase!=5u||settings.store.poisoned||*length>480)return 0;
        if(!ln_state_publish(&settings.store,data,*length))return 0;
        settings.publications++;return 1;
    }
    if(*length<settings.store.length)return 0;
    *length=settings.store.length;for(unsigned n=0;n<*length;n++)data[n]=settings.store.payload[n];return 1;
}
#else
bool ln_n58_boot_settings_arm(void){return false;}
bool ln_n58_boot_settings_interrupt(void){return false;}
bool ln_n58_boot_settings_available(void){return false;}
int ln_n58_boot_settings(bool write,uint8_t *data,uint32_t *length){(void)write;(void)data;(void)length;return 0;}
#endif
