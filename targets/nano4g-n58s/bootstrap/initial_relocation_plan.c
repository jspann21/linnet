#include "volume_initial_relocation.h"
#include "boot/include/linnet_bytes.h"

static const char *const names[LN_N58_RELOCATION_FILES]={
    "LIBRARY.PDB","OS0.LOS","OS1.LOS","RECOVERY.LOS","SCRATCH.BIN","STARTUP.CFG","STATE0.BIN","STATE1.BIN","WORK.BIN"
};
const char *ln_n58_relocation_file_name(unsigned i){return i<LN_N58_RELOCATION_FILES?names[i]:0;}
static bool identity(const uint8_t *p){
    unsigned a=0,b=0;for(unsigned i=0;i<32;i++){a|=p[i];b|=p[i]^255u;}return a&&b;
}
bool ln_n58_relocation_files_seal(struct ln_n58_relocation_files *f){
    if(!f||((uintptr_t)f&3u)||(uintptr_t)f>UINTPTR_MAX-sizeof(*f)||
       !f->epoch||f->epoch==UINT32_MAX||!f->mount_epoch||f->mount_epoch==UINT32_MAX||
       !identity(f->proposal_sha256)||!identity(f->mount_nonce)||!identity(f->initializer_build_id))return false;
    static const uint32_t sizes[9]={0,0x400000u,0x400000u,0,0x400000u,512,512,512,65536};
    struct ln_sha256 h;uint8_t words[8],inventory[32];
    ln_sha256_init(&h);ln_sha256_update(&h,(const uint8_t *)"LNN4FIL1",8);
    ln_write_le32(words,9);ln_sha256_update(&h,words,4);
    for(unsigned i=0;i<9;i++){
        unsigned bytes=f->file[i].bytes,len=0;
        if(!bytes||bytes>0x400000u||(sizes[i]&&bytes!=sizes[i])||!identity(f->file[i].sha256))return false;
        while(names[i][len])len++;
        ln_write_le32(words,len);ln_write_le32(words+4,bytes);ln_sha256_update(&h,words,8);
        ln_sha256_update(&h,(const uint8_t *)names[i],len);ln_sha256_update(&h,f->file[i].sha256,32);
    }
    ln_sha256_finish(&h,inventory);
    ln_sha256_init(&h);ln_sha256_update(&h,(const uint8_t *)"LNN4FSL1",8);
    ln_write_le32(words,f->epoch);ln_write_le32(words+4,f->mount_epoch);ln_sha256_update(&h,words,8);
    ln_sha256_update(&h,f->proposal_sha256,32);ln_sha256_update(&h,f->mount_nonce,32);
    ln_sha256_update(&h,f->initializer_build_id,32);ln_sha256_update(&h,inventory,32);ln_sha256_finish(&h,f->seal);
    for(unsigned n=0;n<32;n++)f->inventory_sha256[n]=inventory[n];
    return true;
}
