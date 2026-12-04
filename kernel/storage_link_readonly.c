/* Shared Link observations, with no storage mutation or restart dependency. */
#include "storage_link.h"
#include "boot/include/linnet_bytes.h"
#include "services/storage/storage.h"
#include "services/storage/block.h"
#include "hal/api/ata.h"
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "hal/s5l8720/recovery.h"
#endif
int ln_storage_link_readonly(const ln_link_frame *q,ln_link_frame *r,uint8_t *reply){
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(q->command==173){
        if(q->flags||!q->sequence||q->length!=4u||!q->payload)return 0;
        unsigned first=ln_read_le32(q->payload);
        r->command=q->command;r->sequence=q->sequence;r->payload=reply;r->length=0;
        r->flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;
        if(ln_n58_recovery_os_map_observe(first,reply)){r->flags=LINNET_LINK_ACK;r->length=1024;}
        return 1;
    }
    if(q->command==160||q->command==168){
        if(q->flags||!q->sequence||q->length)return 0;
        r->command=q->command;r->sequence=q->sequence;r->payload=reply;r->length=0;
        r->flags=LINNET_LINK_ACK|LINNET_LINK_ERROR;
        bool okay=q->command==160?ln_n58_recovery_os_observe(reply):ln_n58_recovery_os_media_observe(reply);
        if(okay){r->flags=LINNET_LINK_ACK;r->length=q->command==160?416:256;}
        return 1;
    }
#endif
    if(q->command!=80&&q->command!=95)return 0;
    if(q->flags||!q->sequence||q->length)return 0;
    r->command=q->command;r->sequence=q->sequence;r->flags=LINNET_LINK_ACK;r->payload=reply;
    if(q->command==80){
        uint32_t words[24];ln_storage_state(words);
        for(unsigned n=0;n<24;n++)ln_write_le32(reply+n*4,words[n]);r->length=96;return 1;
    }
    struct ln_ata_info a;struct ln_block_info b;ln_ata_snapshot(&a);ln_block_snapshot(&b);
    for(unsigned n=0;n<192;n++)reply[n]=0;
    uint32_t state=!a.powered?0:a.sleeping?2:1;
    if(a.initializing||b.power_transition)state=3;
    uint32_t words[16]={0x4944454du,0,(uint32_t)a.sectors,(uint32_t)(a.sectors>>32),
        a.media_kind,a.rotation_rpm,a.logical_sector_bytes,a.physical_sector_bytes,
        a.capabilities,a.quirks,state,a.idle_timeout_us,a.wake_timeout_us,a.poweroffs,a.spinups,b.idle_failures};
    for(unsigned n=0;n<16;n++)ln_write_le32(reply+n*4,words[n]);
    for(unsigned n=0;n<40;n++)reply[64+n]=(uint8_t)a.model[n];
    for(unsigned n=0;n<20;n++)reply[104+n]=(uint8_t)a.serial[n];
    for(unsigned n=0;n<8;n++)reply[124+n]=(uint8_t)a.firmware[n];
    r->length=192;return 1;
}
