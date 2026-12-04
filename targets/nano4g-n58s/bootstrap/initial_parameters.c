#include "initial_parameters.h"
#include "boot/include/linnet_bytes.h"
static bool all(const uint8_t *p,unsigned n,unsigned v){for(unsigned j=0;j<n;j++)if(p[j]!=v)return false;return true;}
static bool identity(const uint8_t *p){return !all(p,32,0)&&!all(p,32,255);}
bool ln_n58_initial_parameters_decode(const uint8_t *p,bool bound,struct ln_n58_initial_parameters *out){
    uintptr_t a=(uintptr_t)p,b=(uintptr_t)out;
    if(!a||!b||(b&3u)||a>UINTPTR_MAX-512u||b>UINTPTR_MAX-sizeof(*out)||
       !(a+512u<=b||b+sizeof(*out)<=a))return false;
    static const uint8_t magic[8]={'L','N','N','4','I','P','P','1'};
    if(!ln_bytes_equal(p,magic,8)||ln_read_le32(p+8)!=1u||ln_read_le32(p+12)!=512u||
       ln_read_le32(p+16)>1u||ln_read_le32(p+36)||!all(p+392,116,0)||
       ln_crc32(p,508)!=ln_read_le32(p+508)||!identity(p+40)||!identity(p+72))return false;
    struct ln_n58_initial_parameters v={.current_bytes=ln_read_le32(p+20),.desired_bytes=ln_read_le32(p+24),
        .apple_bytes=ln_read_le32(p+28),.os_bytes=ln_read_le32(p+32),.initial_os=ln_read_le32(p+16)!=0};
    if(v.current_bytes<1552u||v.current_bytes>0x25200u||v.desired_bytes<1552u||v.desired_bytes>0x25200u||
       v.apple_bytes<1552u||v.apple_bytes>0x25200u||
       !ln_n58_recovery_installation_decode(p+104,bound,&v.installation)||!(v.installation.flags&1u)||
       (v.initial_os?(v.os_bytes<192u||v.os_bytes>0x400000u||!identity(p+360)):
            (v.os_bytes||!all(p+360,32,0))))return false;
    for(unsigned n=0;n<32;n++){v.current_sha256[n]=p[40+n];v.desired_sha256[n]=p[72+n];v.os_sha256[n]=p[360+n];}
    *out=v;return true;
}
