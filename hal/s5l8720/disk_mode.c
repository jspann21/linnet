/* Exclusive native MEDIA view: the OS block/FAT queue is already flushed.
 * This loop retains the admitted ATA adapter and Root/WAL owner. Host writes
 * therefore use the same native journal; reset/eject drains accepted work. */
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
#include "disk_mode.h"
#ifdef LINNET_IMAGE_OS
#include "disk_group.h"
#include "boot/include/sha256.h"
#endif
#ifdef LINNET_IMAGE_OS
#include "link.h"
#endif
#include "msc_usb.h"

#include "hal/api/ata.h"
#include "hal/api/core.h"
#include "hal/api/platform.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/linnet_boot.h"
#include "targets/nano4g-n58s/bootstrap/native_wal_limits.h"
#include "targets/nano4g-n58s/bootstrap/nand_write.h"

#include "targets/nano4g-n58s/bootstrap/storage_timing.h"
#include "recovery.h"
#include "memory_layout.h"
/* USB MSC Bulk-Only Transport, one transparent SCSI direct-access LUN.
 * The filesystem owner must have quiesced before entering this exclusive loop. */
enum { CBW, SEND, READ_WAIT, RECEIVE, WRITE_WAIT, FLUSH_WAIT, DISCARD, STATUS, STATUS_WAIT, INVALID, MAINTENANCE_RECEIVE, FAULT_RESTART_RECEIVE, RAM_RECEIVE, BULK_BEGIN_RECEIVE, BULK_CHUNK_RECEIVE, EJECTED, GROUP_RECEIVE };
enum { WRITE_BUFFER_BYTES=LN_N58_WAL_RUN_PAGES*4096u, READ_BUFFER_BYTES=65536u,
       USB_SEND_BYTES=16384u };
/* USB DMA uses the endpoint buffer. This CPU-only PIO copy can share the
 * cached player RAM reservation with the other native storage owners. */
static uint8_t buffer[WRITE_BUFFER_BYTES>READ_BUFFER_BYTES?WRITE_BUFFER_BYTES:READ_BUFFER_BYTES]
#ifdef LINNET_IMAGE_OS
    __attribute__((section(".native_owner"),aligned(32)));
#else
    __attribute__((aligned(32)));
#endif
static uint8_t wrapper[31],status_bytes[13];
static uint32_t state,tag,residue,length,position,lba,blocks,block_bytes,block_shift,scale,capacity;
static uint32_t batch_blocks,write_batch_bytes;
static uint8_t status,sense_key,sense_code,sense_qualifier,base_fault_capture_step;
static bool direction_in,reading,writing,eject,write_enabled,dirty;
static const char *device_serial;
static uint32_t activity,command_started;
/* Monotonic counters for this disk session. Receive, ATA write and flush
 * intervals are disjoint. The host takes differences across a single file. */
static struct {
    uint32_t commands,fua,bytes,largest,by_size[5],runs,max_run,rx_us,write_us,flush_us,flushes;
    uint32_t ram_count,ram_bytes,ram_us,ram_crc;
} timing;
#ifdef LINNET_IMAGE_OS
/* Snapshot only inside an ATA write. C7 excludes USB, reads, flushes and
 * host observations. Each pair is calls then microseconds, modulo 2^32. */
static struct ln_n58_storage_time *const leaves[]={
    &ln_n58_nand_program_time,&ln_n58_read_by_role[LN_N58_READ_BLANK],
    &ln_n58_read_by_role[LN_N58_READ_VERIFY],&ln_n58_read_by_role[LN_N58_READ_OTHER],
    &ln_n58_sha256_time,&ln_n58_page_encode_time,&ln_n58_page_decode_time,
    &ln_n58_program_profile_time,&ln_n58_witness_compare_time,&ln_n58_witness_save_time
};
enum { detail_count=sizeof(leaves)/sizeof(leaves[0]),detail_bytes=96 };
static struct ln_n58_storage_time detail_start[detail_count],detail_total[detail_count];
static uint32_t sha_start,detail_sha_bytes;
static void detail_begin(void){
    for(unsigned n=0;n<detail_count;n++)detail_start[n]=*leaves[n];
    sha_start=ln_n58_sha256_bytes;
}
static void detail_end(void){
    for(unsigned n=0;n<detail_count;n++){
        detail_total[n].calls+=leaves[n]->calls-detail_start[n].calls;
        detail_total[n].total_us+=leaves[n]->total_us-detail_start[n].total_us;
    }
    detail_sha_bytes+=ln_n58_sha256_bytes-sha_start;
}
#endif
static uint32_t interval_started;
static void write_run(unsigned pages){
#ifdef LINNET_IMAGE_OS
    ln_n58_nand_write_run(pages);
#else
    (void)pages;
#endif
}
static volatile uint32_t diagnostic[64];
static _Noreturn void reset_record(uint32_t reason){
    ln_n58_msc_capture(reason,diagnostic);ln_platform_hardware_reset();
}
_Noreturn void ln_n58_disk_return_failed(enum ln_n58_disk_return_stage stage){
    reset_record((uint32_t)stage);
}
static void put32(uint8_t *p,uint32_t value){p[0]=(uint8_t)(value>>24);p[1]=(uint8_t)(value>>16);p[2]=(uint8_t)(value>>8);p[3]=(uint8_t)value;}
static void failure(uint8_t key,uint8_t code) {
    sense_key=key;sense_code=code;sense_qualifier=0;status=1;reading=writing=false;position=length=0;
    diagnostic[3]++;diagnostic[4]=(uint32_t)key<<8|code;
    for(unsigned i=0;i<4;i++)diagnostic[60+i]=ln_read_le32(wrapper+15+i*4);
    state=residue?(direction_in?SEND:DISCARD):STATUS;
    if(state==DISCARD){length=residue;activity=ln_time_us();}
}
#ifdef LINNET_IMAGE_OS
enum { GROUP_IDLE, GROUP_RECEIVING, GROUP_STAGED, GROUP_ACTIVE, GROUP_DURABLE, GROUP_FAULT, GROUP_DECLINED };
enum { GROUP_BYTES=512u*4096u, GROUP_CHUNK_HEADER=32u, GROUP_PACKET_BYTES=65536u };
static uint8_t group_payload[GROUP_BYTES] __attribute__((section(".disk_group"),aligned(32)));
static struct {
    uint8_t manifest[176]; /* Original C0 identity, nonce, sector, size, SHA-256. */
    uint64_t fence;
    uint32_t received,first_page,phase;
    bool matchable;
} group;
static uint64_t group_generation;
static void group_advance(void){
    if(group_generation!=UINT64_MAX)group_generation++;
}


static void group_poll(void){
    if(group.phase!=GROUP_ACTIVE)return;
    unsigned result=ln_n58_recovery_os_group_result();
    if(result!=1u){
        group.phase=result==2u?GROUP_DURABLE:result==4u?GROUP_DECLINED:GROUP_FAULT;
        group.matchable=group.phase==GROUP_DURABLE;
    }
}
static void group_discard_unsubmitted(void){
    if(group.phase==GROUP_RECEIVING||group.phase==GROUP_STAGED)group.phase=GROUP_DECLINED;
}
static void group_owner_change(void){
    group_advance();group_discard_unsubmitted();group.matchable=false;
}
bool ln_n58_disk_group_matches(uint64_t sector,uint32_t count,const void *data){
    /* Called after ATA bounds checks, before every accepted WRITE, including
     * a duplicate or a normal write outside the staged extent. */
    group_advance();group_discard_unsubmitted();
    if(!group.matchable||group.phase!=GROUP_DURABLE||!count)return false;
    uint64_t start=ln_read_le64(group.manifest+132);
    const uint32_t sectors=GROUP_BYTES/512u;
    if((sector<start&&count<=start-sector)||(sector>=start&&sector-start>=sectors))return false;
    if(data&&sector>=start&&count<=sectors-(sector-start)&&!(sector&7u)&&!(count&7u)&&
       ln_bytes_equal(group_payload+(uint32_t)(sector-start)*512u,data,count*512u))return true;
    group.matchable=false;
    return false;
}
static bool group_context(uint8_t media[256],uint32_t *first_page){
    return write_enabled&&!dirty&&group_generation&&group_generation!=UINT64_MAX&&ln_n58_recovery_os_media_observe(media)&&
        (ln_read_le32(media+140)&0x1ffu)==0xfdu&&!ln_read_le32(media+136)&&
        ln_n58_recovery_os_group_geometry(first_page);
}
static bool group_manifest(const uint8_t *request,bool commit){
    static const uint8_t zero[52]={0};
    uint64_t fence=ln_read_le64(request+192);
    if(!ln_bytes_equal(request,(const uint8_t *)(commit?"LNN4GCM1":"LNN4GBG1"),8)||
       ln_read_le32(request+8)!=1u||ln_read_le32(request+12)!=256u||
       ln_read_le32(request+156)!=GROUP_BYTES||ln_bytes_equal(request+132,zero,16)||
       !fence||fence==UINT64_MAX||!ln_bytes_equal(request+200,zero,sizeof(zero))||ln_read_le32(request+252)!=ln_crc32(request,252))return false;
    bool same=group.phase!=GROUP_IDLE&&fence==group.fence&&ln_bytes_equal(request+16,group.manifest,sizeof(group.manifest));
    if(commit){
        if(!same)return false;
        if(group.phase>=GROUP_ACTIVE)return true; /* Observe prior submission or safe decline. */
        if(group.phase!=GROUP_STAGED)return false;
    }else{
        if(same)return true;
        if(group.phase==GROUP_ACTIVE||group.phase==GROUP_FAULT||
           (group.phase!=GROUP_IDLE&&ln_bytes_equal(request+132,group.manifest+116,16)))return false;
    }
    uint8_t media[256];
    uint32_t first_page;
    uint64_t sector=ln_read_le64(request+148),sectors=(uint64_t)capacity*scale;
    if(fence!=group_generation||!group_context(media,&first_page)||!ln_bytes_equal(request+16,media+16,116)||
       (sector&7u)||sector>sectors||sectors-sector<GROUP_BYTES/512u||
       ((first_page+sector/8u)&511u)){
        if(commit){group.phase=GROUP_DECLINED;return true;}
        return false;
    }
    if(commit){
        if(first_page!=group.first_page)return false;
        group.phase=ln_n58_recovery_os_group_begin(sector,group_payload,group.manifest+144,
            group.manifest,group.manifest+116)?GROUP_ACTIVE:GROUP_DECLINED;
        if(group.phase==GROUP_ACTIVE)group_advance();
    }else{
        __builtin_memcpy(group.manifest,request+16,sizeof(group.manifest));
        group.first_page=first_page;group.received=0;group.fence=fence;
        group.matchable=false;group.phase=GROUP_RECEIVING;
    }
    return true;
}
static bool group_chunk(const uint8_t *packet,uint32_t bytes,uint32_t crc){
    if(group.phase!=GROUP_RECEIVING||bytes<=GROUP_CHUNK_HEADER||bytes>GROUP_PACKET_BYTES||
       !ln_bytes_equal(packet,(const uint8_t *)"LNN4GCH1",8)||
       !ln_bytes_equal(packet+8,group.manifest+116,16)||ln_read_le32(packet+24)!=group.received||
       ln_read_le32(packet+28)!=bytes-GROUP_CHUNK_HEADER||ln_crc32(packet,bytes)!=crc)return false;
    uint32_t count=bytes-GROUP_CHUNK_HEADER;
    if(count>GROUP_BYTES-group.received)return false;
    __builtin_memcpy(group_payload+group.received,packet+GROUP_CHUNK_HEADER,count);
    group.received+=count;
    if(group.received==GROUP_BYTES){
        uint8_t digest[32];struct ln_sha256 hash;
        ln_sha256_init(&hash);ln_sha256_update(&hash,group_payload,GROUP_BYTES);ln_sha256_finish(&hash,digest);
        if(!ln_bytes_equal(digest,group.manifest+144,32)){group.phase=GROUP_DECLINED;return false;}
        group.phase=GROUP_STAGED;
    }
    return true;
}
static bool group_status(uint8_t out[256]){
    uint32_t first_page=group.first_page;
    __builtin_memset(out,0,256);
    if(group.phase==GROUP_IDLE){
        uint8_t media[256];
        if(!group_context(media,&first_page))return false;
        __builtin_memcpy(out+16,media+16,116);
        ln_write_le32(out+156,GROUP_BYTES);
    }else __builtin_memcpy(out+16,group.manifest,sizeof(group.manifest));
    __builtin_memcpy(out,"LNN4GST1",8);ln_write_le32(out+8,1);ln_write_le32(out+12,256);
    ln_write_le32(out+192,group.phase);ln_write_le32(out+196,group.received);
    ln_write_le32(out+200,first_page);ln_write_le32(out+204,GROUP_PACKET_BYTES-GROUP_CHUNK_HEADER);
    ln_write_le32(out+208,block_bytes);ln_write_le64(out+212,group_generation);
    ln_write_le32(out+252,ln_crc32(out,252));return true;
}
#endif

static bool disk_request(enum ln_ata_op operation) {
    bool transfer=operation==LN_ATA_READ || operation==LN_ATA_WRITE;
    if(transfer){
        batch_blocks=(operation==LN_ATA_READ?READ_BUFFER_BYTES:write_batch_bytes)>>block_shift;
        if(batch_blocks>blocks)batch_blocks=blocks;
    }
    /* Physical Windows SRBs use20s, independently of the disk registry65s.
     * All data pieces share15s from CBW, FLUSH ends by17s, leaving transport
     * completion time. A new page gets a4s retirement margin. Accepted NAND
     * still drains to its real journal barrier; a timer never fabricates idle.
     * Media Manager renews HEAD/DATA outside these commands. */
    uint32_t now=ln_time_us(),deadline=command_started+15000000u;
    if(transfer){if((int32_t)(deadline-now)<=4000000)return false;}
    else{
        deadline=now+2000000u;
        if((int32_t)(deadline-(command_started+17000000u))>0)deadline=command_started+17000000u;
        if((int32_t)(deadline-now)<=0)return false;
    }
#ifdef LINNET_IMAGE_OS
    if(operation==LN_ATA_WRITE)detail_begin();
#endif
    bool accepted=ln_ata_start(operation,operation==LN_ATA_READ || operation==LN_ATA_WRITE?(uint64_t)lba*scale:0,
        transfer?batch_blocks*scale:0,
        operation==LN_ATA_READ || operation==LN_ATA_WRITE?buffer:0,deadline);
    if(accepted){
        interval_started=now;
        if(operation==LN_ATA_WRITE)write_run(batch_blocks*block_bytes/4096u);
    }
    return accepted;
}
static void reply(uint32_t bytes,uint32_t allocation) {
    if(!direction_in && residue){failure(5,0x24);return;}
    if(bytes>allocation)bytes=allocation;if(bytes>residue)bytes=residue;
    length=bytes;position=0;state=bytes||residue?SEND:STATUS;
}
static void mode_sense(const uint8_t *c,bool ten) {
    uint8_t page=c[2]&0x3f,pc=c[2]>>6;
    if((page!=0 && page!=8 && page!=0x3f) || c[3] || pc==3){failure(5,0x24);return;}
    uint32_t header=ten?8:4,descriptor=(c[1]&8)?0:8;
    bool long_lba=ten && (c[1]&0x10) && descriptor;
    if(long_lba)descriptor=16;
    buffer[ten?3:2]=write_enabled?0:0x80;
    buffer[ten?7:3]=(uint8_t)descriptor;
    if(descriptor) {
        if(long_lba){buffer[4]=1;put32(buffer+header+4,capacity);put32(buffer+header+12,block_bytes);}
        else {
            uint32_t count=capacity>0xffffff?0xffffff:capacity;
            buffer[header+1]=(uint8_t)(count>>16);buffer[header+2]=(uint8_t)(count>>8);buffer[header+3]=(uint8_t)count;
            buffer[header+6]=(uint8_t)(block_bytes>>8);buffer[header+7]=(uint8_t)block_bytes;
        }
    }
    uint32_t bytes=header+descriptor;
    if(page==8 || page==0x3f){buffer[bytes]=8;buffer[bytes+1]=18;bytes+=20;}
    /* Every completed WRITE is flushed: advertise no volatile write cache. */
    buffer[ten?1:0]=(uint8_t)(bytes-(ten?2:1));
    reply(bytes,ten?ln_read_be16(c+7):c[4]);
}
static void command(void) {
    if(ln_read_le32(wrapper)!=0x43425355u || wrapper[13] || !wrapper[14] || wrapper[14]>16 || (wrapper[12]&0x7f)) {
        ln_n58_msc_stall(true);ln_n58_msc_stall(false);state=INVALID;return;
    }
    tag=ln_read_le32(wrapper+4);residue=ln_read_le32(wrapper+8);direction_in=(wrapper[12]&0x80)!=0;
    command_started=ln_time_us();
    status=0;reading=writing=eject=false;position=length=0;state=STATUS;
    const uint8_t *c=wrapper+15;
    uint32_t slot=12+((c[0]?diagnostic[1]++:diagnostic[1])%8)*6;
    if(c[0]) {
    diagnostic[slot]=ln_time_us();diagnostic[slot+1]=c[0];diagnostic[slot+2]=residue;
    diagnostic[slot+3]=ln_read_be32(c+2);diagnostic[slot+4]=ln_read_le32(c);diagnostic[slot+5]=ln_read_le32(c+4);
    }
    if(c[0]!=0)activity=ln_time_us();
    unsigned family=c[0]>>5,required=family==0?6:family==4?16:family==5?12:10;
    if(wrapper[14]<required){failure(5,0x24);return;}
    /* A mounted file group can receive background filesystem I/O while the
     * native owner is busy. Return CHECK CONDITION before submitting ATA. */
    bool media_io=c[0]==0x28||c[0]==0x2a||c[0]==0x35||c[0]==0x1b||c[0]==0x2f;
#ifdef LINNET_IMAGE_OS
    if(group.phase==GROUP_ACTIVE&&(media_io||c[0]==0xc1||c[0]==0xc4||c[0]==0xc8||c[0]==0xc9)){
        failure(2,0x04);
        if(media_io)sense_qualifier=0x07; /* Logical unit not ready, operation in progress. */
        return;
    }
    if(c[0]>=0xcbu&&c[0]<=0xcdu&&ln_n58_bulk_upload_live()){failure(2,0x04);return;}
#endif
    if(ln_n58_recovery_os_media_busy()&&media_io){
        failure(2,0x04);return;
    }
    for(unsigned i=0;i<64;i++)buffer[i]=0;
    switch(c[0]) {
    case 0: /* TEST UNIT READY */
    case 0x1e: /* PREVENT/ALLOW MEDIUM REMOVAL */
    case 0x2f: /* VERIFY(10), no BYTCHK payload */
        if(residue || (c[0]==0x2f && (c[1]&2)))failure(5,0x24);
        break;
    case 3: /* REQUEST SENSE */
        buffer[0]=0x70;buffer[2]=sense_key;buffer[7]=10;buffer[12]=sense_code;buffer[13]=sense_qualifier;
        reply(18,c[4]);sense_key=sense_code=sense_qualifier=0;break;
    case 0x12: /* INQUIRY */
        if(c[1]&1) {
            buffer[1]=c[2];
            if(c[2]==0){buffer[3]=3;buffer[4]=0;buffer[5]=0x80;buffer[6]=0x83;reply(7,c[4]);}
            else if(c[2]==0x80){buffer[3]=16;for(unsigned i=0;i<16;i++)buffer[4+i]=(uint8_t)device_serial[i];reply(20,c[4]);}
            else if(c[2]==0x83){buffer[3]=20;buffer[4]=2;buffer[7]=16;for(unsigned i=0;i<16;i++)buffer[8+i]=(uint8_t)device_serial[i];reply(24,c[4]);}
            else failure(5,0x24);
            break;
        }
        buffer[1]=0x80;buffer[2]=4;buffer[3]=2;buffer[4]=31;
        {static const char text[]="LINNET  IPOD NANO       0001";for(unsigned i=0;i<28;i++)buffer[8+i]=(uint8_t)text[i];}
        reply(36,c[4]);break;
    case 0x1a: /* MODE SENSE(6), no block descriptor */
        mode_sense(c,false);break;
    case 0x5a: /* MODE SENSE(10) */
        mode_sense(c,true);break;
    case 0x9e: /* READ CAPACITY(16) */
        if((c[1]&31)!=0x10){failure(5,0x24);break;}
        put32(buffer+4,capacity-1);put32(buffer+8,block_bytes);reply(32,ln_read_be32(c+10));break;
    case 0xa0: /* REPORT LUNS */
        buffer[3]=8;reply(16,ln_read_be32(c+6));break;
    case 0x23: /* READ FORMAT CAPACITIES */
        buffer[3]=8;put32(buffer+4,capacity);buffer[8]=2;
        buffer[10]=(uint8_t)(block_bytes>>8);buffer[11]=(uint8_t)block_bytes;
        reply(12,ln_read_be16(c+7));break;
    case 0x25: /* READ CAPACITY(10) */
        put32(buffer,capacity-1);put32(buffer+4,block_bytes);reply(8,8);break;
    case 0x28:case 0x2a: /* READ/WRITE(10) */
        lba=ln_read_be32(c+2);blocks=ln_read_be16(c+7);
        if(lba>capacity || blocks>capacity-lba){failure(5,0x21);break;}
        if(residue!=blocks*block_bytes || direction_in!=(c[0]==0x28)){status=2;failure(5,0x24);status=2;break;}
        if(!blocks)break;
        if(c[0]==0x2a && !write_enabled){failure(7,0x27);break;}
#ifdef LINNET_IMAGE_OS
        if(c[0]==0x2a&&ln_n58_bulk_upload_live()){failure(7,0x27);break;}
#endif
        reading=c[0]==0x28;writing=!reading;
        if(reading){if(!disk_request(LN_ATA_READ))failure(3,0x11);else state=READ_WAIT;}
        else {
            timing.commands++;if(c[1]&8u)timing.fua++;
            if(residue>timing.largest)timing.largest=residue;
            unsigned bucket=residue<=4096u?0u:residue<=32768u?1u:residue<=65536u?2u:residue<=131072u?3u:4u;
            timing.by_size[bucket]++;
            state=RECEIVE;batch_blocks=write_batch_bytes>>block_shift;if(batch_blocks>blocks)batch_blocks=blocks;
            length=batch_blocks*block_bytes;interval_started=ln_time_us();
        }
        break;
    case 0xc5: /* Read-only cumulative MSC layer timing, fixed little-endian v1. */
        if(wrapper[14]!=16u||residue!=96u||!direction_in||c[1]!=1u||ln_read_be32(c+2)!=0x4c4e4e34u||
           ln_read_be32(c+6)!=96u||ln_read_be32(c+10)||ln_read_be16(c+14)){failure(5,0x24);break;}
        for(unsigned i=0;i<96u;i++)buffer[i]=0;
        ln_write_le32(buffer,0x3157344eu);ln_write_le32(buffer+4,96u);
        {
            const uint32_t fields[]={timing.commands,timing.fua,timing.bytes,timing.largest,
                timing.by_size[0],timing.by_size[1],timing.by_size[2],timing.by_size[3],timing.by_size[4],
                timing.runs,timing.max_run,timing.rx_us,timing.write_us,timing.flush_us,timing.flushes,
                timing.ram_count,timing.ram_bytes,timing.ram_us,timing.ram_crc};
            for(unsigned n=0;n<sizeof(fields)/sizeof(fields[0]);n++)ln_write_le32(buffer+8u+4u*n,fields[n]);
        }
        ln_write_le32(buffer+92,ln_crc32(buffer,92));reply(96u,96u);break;
#ifdef LINNET_IMAGE_OS
    case 0xc7: /* Read-only per-ATA-write breakdown. */
        if(wrapper[14]!=16u||residue!=detail_bytes||!direction_in||c[1]!=1u||
           ln_read_be32(c+2)!=0x4c4e4e34u||ln_read_be32(c+6)!=detail_bytes||
           ln_read_be32(c+10)||ln_read_be16(c+14)){failure(5,0x24);break;}
        ln_write_le32(buffer,0x3141344eu);ln_write_le32(buffer+4,detail_bytes);
        for(unsigned n=0;n<detail_count;n++){
            ln_write_le32(buffer+8+8*n,detail_total[n].calls);
            ln_write_le32(buffer+12+8*n,detail_total[n].total_us);
        }
        ln_write_le32(buffer+88,detail_sha_bytes);
        ln_write_le32(buffer+92,ln_crc32(buffer,92));reply(detail_bytes,detail_bytes);break;
#endif
#ifdef LINNET_IMAGE_OS
    case 0xc8: /* Normal OS RAM upload manifest, no NAND admission. */
    case 0xc9: /* One exact contiguous nonce-bound RAM packet. */
        if(!write_enabled||wrapper[14]!=16u||direction_in||c[1]!=1u||
           ln_read_be32(c+2)!=0x4c4e4e34u||ln_read_be16(c+14)||
           (c[0]==0xc8?(residue!=256u||ln_read_be32(c+6)!=256u||ln_read_be32(c+10)):
                        (residue!=65536u||ln_read_be32(c+6)!=65536u))){failure(5,0x24);break;}
        group_owner_change();
        length=residue;position=0;state=c[0]==0xc8?BULK_BEGIN_RECEIVE:BULK_CHUNK_RECEIVE;break;
    case 0xca: /* Fixed read-only volatile RAM owner status. */
        if(wrapper[14]!=16u||residue!=256u||!direction_in||c[1]!=1u||
           ln_read_be32(c+2)!=0x4c4e4e34u||ln_read_be32(c+6)!=256u||ln_read_be32(c+10)||
           ln_read_be16(c+14)||!ln_n58_bulk_upload_status(buffer)){failure(5,0x24);break;}
        reply(256u,256u);break;
#endif
#ifdef LINNET_IMAGE_OS
    case 0xcb:case 0xcc:case 0xcd:case 0xce: /* Stage, submit or observe one complete logical group. */
        if(!write_enabled||wrapper[14]!=16u||direction_in!=(c[0]==0xceu)||c[1]!=1u||
           ln_read_be32(c+2)!=0x4c4e4e34u||ln_read_be32(c+6)!=residue||ln_read_be16(c+14)||
           (c[0]==0xccu?(residue<=GROUP_CHUNK_HEADER||residue>GROUP_PACKET_BYTES):
                       (residue!=256u||ln_read_be32(c+10)))){failure(5,0x24);break;}
        if(c[0]==0xceu){
            if(group_status(buffer))reply(256u,256u);else failure(2,0x04);
        }else{length=residue;position=0;state=GROUP_RECEIVE;}
        break;
#endif
    case 0xc6: /* A fixed 64 KiB RAM receive through the normal bulk endpoint. */
        if(sizeof(buffer)<65536u||wrapper[14]!=16u||residue!=65536u||direction_in||c[1]!=1u||
           ln_read_be32(c+2)!=0x4c4e4e34u||ln_read_be32(c+6)!=65536u||ln_read_be32(c+10)||ln_read_be16(c+14)){
            failure(5,0x24);break;
        }
        length=residue;state=RAM_RECEIVE;interval_started=ln_time_us();break;
    case 0xc0: /* Read-only native MEDIA window observation. */
        if(wrapper[14]!=16u||residue!=256u||!direction_in||c[1]!=1u||c[2]!='L'||c[3]!='N'||c[4]!='N'||c[5]!='4'||
           ln_read_be32(c+6)!=256u||c[10]||c[11]||c[12]||c[13]||c[14]||c[15]||
           !ln_n58_recovery_os_media_observe(buffer)){failure(5,0x24);break;}
        reply(256u,256u);break;
    case 0xc2: /* Read-only retained diagnostics, including a terminal native fault. */
        if(wrapper[14]!=16u||residue!=4096u||!direction_in||c[1]!=1u||c[2]!='L'||c[3]!='N'||c[4]!='N'||c[5]!='4'||
           ln_read_be32(c+6)!=4096u||c[10]||c[11]||c[12]||c[13]||c[14]||c[15]){failure(5,0x24);break;}
        {const volatile uint8_t *saved=(const volatile uint8_t *)(uintptr_t)LINNET_MAILBOX_ADDRESS;
         for(unsigned n=0;n<4096u;n++)buffer[n]=saved[n];}
        reply(4096u,4096u);break;
    case 0xc3: /* Fixed, CRC-bound retained PREFIX fault pages. No NAND read. */
        if(wrapper[14]!=16u||residue!=4096u||!direction_in||c[1]!=1u||c[2]!='L'||c[3]!='N'||c[4]!='N'||c[5]!='4'||
           ln_read_be32(c+6)!=4096u||c[11]||c[12]||c[13]||c[14]||c[15]||
           !ln_n58_recovery_os_reclaim_fault_export(c[10],buffer)){failure(5,0x24);break;}
        reply(4096u,4096u);break;
    case 0xc4: /* One explicit restart token after host fault capture. */
#ifdef LINNET_IMAGE_OS
        if(ln_n58_bulk_upload_live()){failure(5,0x24);break;}
#endif
        if(!write_enabled||wrapper[14]!=16u||residue!=256u||direction_in||
           c[1]!=1u||c[2]!='L'||c[3]!='N'||c[4]!='N'||c[5]!='4'||
           ln_read_be32(c+6)!=256u||c[10]||c[11]||c[12]||c[13]||c[14]||c[15]){failure(5,0x24);break;}
        length=256u;position=0;state=FAULT_RESTART_RECEIVE;break;
    case 0xc1: /* One nonce-bound asynchronous maintenance window. */
#ifdef LINNET_IMAGE_OS
        if(ln_n58_bulk_upload_live()){failure(5,0x24);break;}
#endif
        if(!write_enabled||wrapper[14]!=16u||residue!=256u||direction_in||
           c[1]!=1u||c[2]!='L'||c[3]!='N'||c[4]!='N'||c[5]!='4'||
           ln_read_be32(c+6)!=256u||c[10]||c[11]||c[12]||c[13]||c[14]||c[15]){
            failure(5,0x24);break;
        }
#ifdef LINNET_IMAGE_OS
        group_owner_change();
#endif
        length=256u;position=0;state=MAINTENANCE_RECEIVE;break;
    case 0x35: /* SYNCHRONIZE CACHE */
    case 0x1b: /* START STOP UNIT */
        if(residue){failure(5,0x24);break;}
        if(c[0]==0x1b && (c[4]&1))break;
        eject=c[0]==0x1b && (c[4]&3)==2;
        if(!disk_request(LN_ATA_FLUSH))failure(4,0x44);else state=FLUSH_WAIT;
        break;
    default:failure(5,0x20);break;
    }
}
static void step(void) {
    struct ln_ata_result result;
    if(state==READ_WAIT || state==WRITE_WAIT || state==FLUSH_WAIT) {
        if(!ln_ata_take(&result))return;
        if(state==WRITE_WAIT){
            write_run(0);timing.write_us+=ln_time_us()-interval_started;
#ifdef LINNET_IMAGE_OS
            detail_end();
#endif
        }else if(state==FLUSH_WAIT){timing.flush_us+=ln_time_us()-interval_started;timing.flushes++;}
        diagnostic[5]=result.status;diagnostic[6]=result.sectors_done;
        if(result.status || ((state==READ_WAIT || state==WRITE_WAIT) && result.sectors_done!=batch_blocks*scale)) {
            failure(3,state==READ_WAIT?0x11:0x0c);return;
        }
        if(state==READ_WAIT){length=batch_blocks*block_bytes;position=0;state=SEND;return;}
        if(state==FLUSH_WAIT){dirty=false;state=STATUS;return;}
        timing.runs++;timing.bytes+=batch_blocks*block_bytes;
        if(batch_blocks*block_bytes>timing.max_run)timing.max_run=batch_blocks*block_bytes;
        lba+=batch_blocks;blocks-=batch_blocks;position=0;
        if(blocks){batch_blocks=write_batch_bytes>>block_shift;if(batch_blocks>blocks)batch_blocks=blocks;length=batch_blocks*block_bytes;state=RECEIVE;interval_started=ln_time_us();}
        else if(disk_request(LN_ATA_FLUSH))state=FLUSH_WAIT;else failure(4,0x44);
        return;
    }
    if(state==CBW) {
        position+=(uint32_t)ln_n58_msc_storage_read(wrapper+position,sizeof(wrapper)-position);
        if(position==sizeof(wrapper))command();
    } else if(state==SEND) {
        uint32_t bytes=length-position;
        if(bytes>USB_SEND_BYTES)bytes=USB_SEND_BYTES;
        if(!ln_n58_msc_storage_write(buffer+position,bytes))return;
        position+=bytes;residue-=bytes;
        if(position==length) {
            if(reading){blocks-=batch_blocks;lba+=batch_blocks;}
            if(reading && blocks) {
                if(disk_request(LN_ATA_READ))state=READ_WAIT;else failure(3,0x11);
            } else state=STATUS;
        }
    } else if(state==RECEIVE||state==RAM_RECEIVE) {
        uint32_t bytes=(uint32_t)ln_n58_msc_storage_read(buffer+position,length-position);position+=bytes;residue-=bytes;
        if(bytes)activity=ln_time_us();
        if(position==length){
            uint32_t elapsed=ln_time_us()-interval_started;
            if(state==RAM_RECEIVE){
                timing.ram_us+=elapsed;timing.ram_count++;timing.ram_bytes+=length;
                timing.ram_crc=ln_crc32(buffer,length);state=STATUS;return;
            }
            timing.rx_us+=elapsed;
            if(disk_request(LN_ATA_WRITE)){dirty=true;state=WRITE_WAIT;}else failure(3,0x0c);
        }
    } else if(state==MAINTENANCE_RECEIVE||state==FAULT_RESTART_RECEIVE||
              state==BULK_BEGIN_RECEIVE||state==BULK_CHUNK_RECEIVE) {
        uint32_t bytes=(uint32_t)ln_n58_msc_storage_read(buffer+position,length-position);
        position+=bytes;residue-=bytes;if(bytes)activity=ln_time_us();
        if(position==length){
            bool accepted;
#ifdef LINNET_IMAGE_OS
            if(state==BULK_BEGIN_RECEIVE)accepted=ln_n58_bulk_upload_begin(buffer);
            else if(state==BULK_CHUNK_RECEIVE)accepted=ln_n58_bulk_upload_chunk(buffer,ln_read_be32(wrapper+25));
            else
#endif
            accepted=state==FAULT_RESTART_RECEIVE?ln_n58_recovery_os_reclaim_fault_restart(buffer):ln_n58_recovery_os_media_begin(buffer);
            if(accepted)state=STATUS;
            else failure(5,0x24);
        }
#ifdef LINNET_IMAGE_OS
    } else if(state==GROUP_RECEIVE){
        uint32_t bytes=(uint32_t)ln_n58_msc_storage_read(buffer+position,length-position);
        position+=bytes;residue-=bytes;if(bytes)activity=ln_time_us();
        if(position==length){
            bool accepted=wrapper[15]==0xccu?group_chunk(buffer,length,ln_read_be32(wrapper+25)):
                group_manifest(buffer,wrapper[15]==0xcdu);
            if(accepted)state=STATUS;else failure(5,0x24);
        }
#endif
    } else if(state==DISCARD) {
        uint32_t bytes=length>sizeof(buffer)?sizeof(buffer):length;
        bytes=(uint32_t)ln_n58_msc_storage_read(buffer,bytes);
        if(bytes)activity=ln_time_us();
        length-=bytes;if(!length)state=STATUS;
    } else if(state==STATUS) {
        if(dirty){if(disk_request(LN_ATA_FLUSH))state=FLUSH_WAIT;else reset_record(10);return;}
        ln_write_le32(status_bytes,0x53425355u);ln_write_le32(status_bytes+4,tag);ln_write_le32(status_bytes+8,residue);status_bytes[12]=status;
        if(ln_n58_msc_storage_write(status_bytes,sizeof(status_bytes)))state=STATUS_WAIT;
    } else if(state==STATUS_WAIT) {
        if(!ln_n58_msc_flush(ln_time_us()+2000000u))reset_record(6);
        /* The desktop checks two C2 snapshots and then rereads C0. */
        if(status||wrapper[15]==0xc1)base_fault_capture_step=0;
        else if(wrapper[15]==0xc2){
            if(!ln_n58_recovery_os_base_fault_idle(buffer+0xc00u))base_fault_capture_step=0;
            else if(!base_fault_capture_step||base_fault_capture_step==3u)base_fault_capture_step=1u;
            else base_fault_capture_step=2u;
        }else if(wrapper[15]==0xc0&&base_fault_capture_step==2u)base_fault_capture_step=3u;
        else if(base_fault_capture_step<3u)base_fault_capture_step=0;
        if(eject && !status){state=EJECTED;return;}
        state=CBW;position=0;
    }
}
/* Finish the current bounded PIO operation and flush any submitted writes.
 * A reset never reports success while ATA still owns the shared buffer. */
static bool drain(void) {
    struct ln_ata_state drive;struct ln_ata_result result;
    bool flush_started=false;
    for(;;) {
        ln_ata_step(ln_time_us());ln_ata_state_snapshot(&drive);
        /* Service control SETUP while retaining the old ATA buffer. BOT reset
         * acknowledgement remains deferred until actual retirement below. */
        (void)ln_n58_msc_poll();
        if(ln_ata_take(&result)) {
            if(result.status)return false;
            if(flush_started || state==FLUSH_WAIT)dirty=false;
        }
#ifdef LINNET_IMAGE_OS
        group_poll();
        if(group.phase==GROUP_ACTIVE){ln_core_watchdog_feed();continue;}
#endif
        if(!drive.busy) {
            if(!dirty){write_run(0);return true;}
            if(!disk_request(LN_ATA_FLUSH))return false;
            flush_started=true;
        }
        ln_core_watchdog_feed();
    }
}
void ln_n58_disk_mode(const char *serial,uint32_t sector_bytes,bool writable) {
    if(sector_bytes!=512 && sector_bytes!=2048 && sector_bytes!=4096)ln_platform_hardware_reset();
    block_bytes=sector_bytes;block_shift=sector_bytes==4096u?12u:sector_bytes==2048u?11u:9u;
    scale=sector_bytes>>9;write_enabled=writable;state=CBW;position=0;
    device_serial=serial;activity=ln_time_us();dirty=eject=reading=writing=false;
    base_fault_capture_step=sense_key=sense_code=sense_qualifier=status=0;
    timing=(__typeof__(timing)){0};
#ifdef LINNET_IMAGE_OS
    group=(__typeof__(group)){0};group_advance();
    __builtin_memset(detail_total,0,sizeof detail_total);detail_sha_bytes=0;
#endif
    for(unsigned i=0;i<64;i++)diagnostic[i]=0;
    diagnostic[0]=0x4443534du;diagnostic[2]=sector_bytes;
    ln_core_watchdog_arm(); /* Keep the flushed native ATA/Root owner. */
    struct ln_ata_state drive;
    do {ln_ata_step(ln_time_us());ln_ata_state_snapshot(&drive);ln_core_watchdog_feed();}while(drive.initializing);
    uint64_t logical_sectors=drive.sectors>>(sector_bytes==4096?3:sector_bytes==2048?2:0);
    if(!drive.initialized || drive.failed || !drive.can_flush || logical_sectors>UINT32_MAX)reset_record(9);
    capacity=(uint32_t)logical_sectors;
    write_batch_bytes=WRITE_BUFFER_BYTES;
    if(!ln_n58_msc_storage_init(serial))reset_record(1);
    uint32_t connection=ln_n58_msc_generation();
    uint32_t blink_started=ln_time_us();
    uint32_t idle_started=blink_started;
    uint32_t disconnected_at=blink_started;

    for(;;) {
        diagnostic[7]=state;diagnostic[8]=position;diagnostic[9]=lba;diagnostic[10]=residue;
        /* Read-only probes can expire safely. Writable host filesystems retain
         * ownership until eject, transport failure, or physical disconnect. */
        if(!writable && ln_time_us()-activity>120000000u){(void)drain();reset_record(8);}
        ln_ata_step(ln_time_us());
#ifdef LINNET_IMAGE_OS
        group_poll();
#endif
        if(!ln_n58_msc_poll()){(void)drain();reset_record(2);}
        if(ln_n58_msc_storage_reset_pending() || connection!=ln_n58_msc_generation()) {
            if(!drain())reset_record(4);
            if(ln_n58_msc_storage_reset_pending() && !ln_n58_msc_storage_reset_complete())reset_record(4);
#ifdef LINNET_IMAGE_OS
            group_owner_change();
#endif
            base_fault_capture_step=0;connection=ln_n58_msc_generation();state=CBW;position=0;
            idle_started=ln_time_us();
        }
        if(((state==RECEIVE||state==GROUP_RECEIVE||state==RAM_RECEIVE||state==BULK_BEGIN_RECEIVE||state==BULK_CHUNK_RECEIVE||state==DISCARD)&&ln_time_us()-command_started>=17000000u)||
           ((state==RECEIVE || state==MAINTENANCE_RECEIVE || state==FAULT_RESTART_RECEIVE || state==DISCARD || state==INVALID) && ln_time_us()-activity>15000000u)) {
            (void)drain();reset_record(5);
        }
        bool was_idle=state==CBW && position==0;
        if(ln_n58_msc_connected())step();
        if(state==EJECTED){
            /* START STOP completed its real ATA FLUSH and the host took the
             * successful CSW. Retire both owners before remounting FAT. */
            if(dirty||!drain()||ln_n58_recovery_os_media_busy()||
               !ln_n58_msc_stop()||ln_n58_msc_stop_diagnostics()!=0x2fu)reset_record(7);
#ifdef LINNET_IMAGE_OS
            group_owner_change();
#endif
            ln_n58_msc_capture(LN_N58_DISK_CLOSED,diagnostic);
            return;
        }
        /* Wait until the full command and status exchange have been quiet.
         * The text remains visible in both blink phases. */
        uint32_t now=ln_time_us();
        if(ln_n58_msc_connected())disconnected_at=now;
        else if(now-disconnected_at>=30000000u){(void)drain();reset_record(3);}
        bool idle=state==CBW && position==0;
        if(!idle || !was_idle)idle_started=now;
        /* The failed READ and its CSW must retire before a software recovery.
         * Never manufacture a successful FLUSH or reset an accepted mutation. */
        if(idle&&!dirty&&now-idle_started>=1000000u&&
           ln_n58_recovery_os_read_fault_reset_ready())reset_record(11);
        if(idle&&!dirty&&now-idle_started>=1000000u&&
           (ln_n58_recovery_os_media_fault_reset_ready()||
            (base_fault_capture_step==3u&&ln_n58_recovery_os_base_fault_idle(0))))reset_record(12);
        if(idle && now-idle_started>=250000u && now-blink_started>=1200000u){
            ln_core_watchdog_feed();
            blink_started=ln_time_us();
        }
        ln_core_watchdog_feed();
    }
}

#endif
