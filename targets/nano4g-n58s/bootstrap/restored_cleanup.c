/* Retirement after an independently authenticated factory Apple restoration.
 * This owner NEVER mounts, replays or writes back the discarded native volume.
 * Bound preimages supplement canonical native record/identity validation. They
 * do not replace it. Only secondary block zero can be erased by boot_backup.c.
 */
#include "restored_cleanup.h"
#include "restored_cleanup_parameters.h"
#include "recovery_root.h"
#include "recovery_context.h"
#include "recovery_plan_lz4.h"
#include "boot/include/linnet_bytes.h"
static const volatile uint8_t restored_parameters[256]=LINNET_RESTORED_CLEANUP_PARAMETERS;
static uint8_t scratch[4096] __attribute__((aligned(8)));
static bool same(const uint8_t *a,const volatile uint8_t *b,unsigned bytes){
    for(unsigned n=0;n<bytes;n++)if(a[n]!=b[n])return false;return true;
}
static bool identity(const uint8_t *p){
    unsigned zero=0,ff=0;for(unsigned n=0;n<32;n++){zero|=p[n];ff|=p[n]^255u;}return zero&&ff;
}
bool ln_n58_restored_binding(unsigned chip,unsigned stride,unsigned bank,unsigned row){
    uint8_t p[256];for(unsigned n=0;n<256;n++)p[n]=restored_parameters[n];
    if(bank<1u||bank>3u||!same(p,(const uint8_t *)"LNN4RAC1",8)||
       ln_read_le32(p+8)!=1u||ln_read_le32(p+12)!=256u||
       ln_read_le32(p+16)!=chip||ln_read_le32(p+20)!=stride||
       ln_read_le32(p+24+4u*bank)!=row||!identity(p+40)||
       ln_crc32(p,252)!=ln_read_le32(p+252))return false;
    for(unsigned n=72;n<200;n+=32)if(!identity(p+n))return false;
    for(unsigned n=200;n<252;n++)if(p[n])return false;
    return true;
}
bool ln_n58_restored_digest(unsigned bank,const uint8_t digest[32]){
    return bank<4u&&same(digest,restored_parameters+72+32u*bank,32);
}
bool ln_n58_restored_frame(unsigned bank,const uint8_t *f){
    if(bank<1u||bank>3u)return false;
    if(same(f,(const uint8_t *)"LNN4JPG4",8)){
        struct ln_n58_recovery_root root;
        return ln_n58_recovery_root_frame_record(f,bank-1u,&root,scratch)&&
            root.native_ownership&&same(root.state.installation_id,restored_parameters+40,32);
    }
    bool map=same(f,(const uint8_t *)"LNN4RMF1",8);
    bool context=same(f,(const uint8_t *)"LNN4CTF1",8);
    bool plan=same(f,(const uint8_t *)"LNN4DPF1",8);
    if((!map&&!context&&!plan)||ln_read_le32(f+8)!=1u||ln_read_le32(f+12)!=1536u||
       ln_read_le32(f+16)!=bank-1u||!same(f+64,restored_parameters+40,32)||
       !identity(f+32)||!identity(f+96)||ln_read_le32(f+1532)!=ln_crc32(f,1532))return false;
    unsigned index=ln_read_le32(f+20),parts=ln_read_le32(f+24),bytes=ln_read_le32(f+28);
    if(map){
        if(bytes<144u||bytes>LN_N58_RECOVERY_MAP_MAX||(bytes-132u)%12u||parts!=(bytes+1403u)/1404u)return false;
    }else if(plan){
        if(bytes<516u||bytes>LN_N58_PLAN_STORED_MAX||parts!=(bytes+1403u)/1404u)return false;
    }else if(bytes!=LN_N58_CONTEXT_BYTES||parts!=LN_N58_CONTEXT_FRAGMENTS)return false;
    if(index>=parts)return false;
    unsigned count=bytes-index*1404u;if(count>1404u)count=1404u;
    for(unsigned n=128u+count;n<1532u;n++)if(f[n]!=255u)return false;
    return true;
}
