#include "recovery_context.h"
#include "boot/include/linnet_bytes.h"
#include "boot/include/sha256.h"
_Static_assert(sizeof(struct ln_n58_context_unit)==8,"Context unit layout changed");
static bool span(const void *p,unsigned n){return p&&(uintptr_t)p<=UINTPTR_MAX-n;}
static bool separate(const void *a,unsigned an,const void *b,unsigned bn){
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return span(a,an)&&span(b,bn)&&(x+an<=y||y+bn<=x);
}
static bool equal(const uint8_t *a,const uint8_t *b,unsigned n){return ln_bytes_equal(a,b,n)!=0;}
static bool identity(const uint8_t *p){
    unsigned a=0,b=0;for(unsigned n=0;n<32;n++){a|=p[n];b|=p[n]^255u;}return a&&b;
}
static void hash(const uint8_t *p,unsigned n,uint8_t d[32]){
    struct ln_sha256 h;ln_sha256_init(&h);ln_sha256_update(&h,p,n);ln_sha256_finish(&h,d);
}
static const uint8_t magic[]={'L','N','N','4','C','T','X','1'};
static const uint8_t magic2[]={'L','N','N','4','C','T','X','2'};
static const uint8_t frame_magic[]={'L','N','N','4','C','T','F','1'};
bool ln_n58_context_capacity(unsigned capacity,unsigned tears,unsigned fragments){
    if(capacity<8u||capacity>126u||!tears||tears>125u||!fragments||fragments>9u)return false;
    /* First rebuilt member spends K+2 attempts, then two other GC rounds
     * spend four more. Keep one publication attempt budget after that. */
    return tears+1u<=capacity/(fragments+3u+7u);
}
bool ln_n58_context_policy_valid(const struct ln_n58_context_policy *p){
    if(!span(p,sizeof(*p))||((uintptr_t)p&3u)||!ln_n58_recovery_policy_valid(&p->recovery)||
       p->usable<=23u||p->usable>p->recovery.blocks||!p->media_pages)return false;
    /* Legacy FTL capacity excludes its23 reserved virtual superblocks. This
     * is a format bound, independent of the media window or512-byte I/O unit. */
    uint64_t limit=(uint64_t)(p->usable-23u)*p->recovery.banks*128u;
    return p->media_first_page<limit&&p->media_pages<=limit-p->media_first_page;
}
bool ln_n58_context_policy_from_root(const struct ln_n58_recovery_root *r,struct ln_n58_context_policy *out){
    if(!separate(r,sizeof(*r),out,sizeof(*out))||((uintptr_t)r&7u)||((uintptr_t)out&3u)||
       !ln_n58_recovery_root_same_membership(r,r)||!(r->state.flags&LN_N58_JOURNAL_ROOT_OPEN))return false;
    struct ln_n58_context_policy p={.recovery={.banks=4,.blocks=r->state.physical_blocks,
        .image_bytes=r->recovery_bytes,.wal_abi=r->wal_abi},.usable=r->state.usable,
        .media_first_page=r->state.media_first_page,.media_pages=r->state.media_pages};
    for(unsigned n=0;n<32;n++){
        p.recovery.installation_id[n]=r->state.installation_id[n];
        p.recovery.mount_nonce[n]=r->state.mount_nonce[n];p.recovery.image_sha256[n]=r->recovery_sha256[n];
    }
    if(!ln_n58_context_policy_valid(&p))return false;
    *out=p;return true;
}
static void get(const uint8_t *d,struct ln_n58_context_unit *u){
    u->block=ln_read_le16(d);u->virtual_block=ln_read_le16(d+2);u->ce=d[4];u->role=d[5];
    u->reserved[0]=d[6];u->reserved[1]=d[7];
}
static bool units_valid(const struct ln_n58_context_policy *p,unsigned kind,const uint16_t *controls,
    const void *units,unsigned count,bool wire){
    if(!count||count>LN_N58_CONTEXT_UNITS)return false;
    unsigned metadata=0,data=0;
    for(unsigned n=0;n<count;n++){
        struct ln_n58_context_unit u;
        if(wire)get((const uint8_t *)units+n*8u,&u);else u=((const struct ln_n58_context_unit *)units)[n];
        if(u.ce>=p->recovery.banks||!u.block||u.block>=p->recovery.blocks||u.reserved[0]||u.reserved[1]||
           !u.role||u.role>LN_N58_CONTEXT_RETIRED)return false;
        if(u.role==LN_N58_CONTEXT_RETIRED){
            if(kind!=LN_N58_CONTEXT_DRAIN||u.virtual_block!=UINT16_MAX)return false;
        }else if(u.virtual_block>=p->usable||u.virtual_block==controls[0]||
            u.virtual_block==controls[1]||u.virtual_block==controls[2])return false;
        unsigned members=0;
        for(unsigned j=0;j<count;j++){
            struct ln_n58_context_unit v;
            if(wire)get((const uint8_t *)units+j*8u,&v);else v=((const struct ln_n58_context_unit *)units)[j];
            if(j<n&&(v.ce>u.ce||(v.ce==u.ce&&v.block>=u.block)))return false;
            if(u.role!=LN_N58_CONTEXT_RETIRED&&v.virtual_block==u.virtual_block){
                if(v.role!=u.role||v.ce>=p->recovery.banks||(members&(1u<<v.ce)))return false;
                members|=1u<<v.ce;
            }
        }
        if(u.role!=LN_N58_CONTEXT_RETIRED&&members!=(1u<<p->recovery.banks)-1u)return false;
        if(!u.ce){if(u.role==LN_N58_CONTEXT_METADATA)metadata++;if(u.role==LN_N58_CONTEXT_DATA)data++;}
    }
    return kind!=LN_N58_CONTEXT_INIT||(metadata>=7u&&data);
}
static bool controls_valid(const struct ln_n58_context_policy *p,const uint16_t *c){
    return c[0]&&c[1]&&c[2]&&c[0]<p->usable&&c[1]<p->usable&&c[2]<p->usable&&
        c[0]!=c[1]&&c[0]!=c[2]&&c[1]!=c[2];
}
static bool padding(const uint8_t *d,unsigned first,unsigned end){
    for(unsigned n=first;n<end;n++)if(d[n]!=255u)return false;
    return true;
}
/* The saved evidence is historical provenance, never a fresh blank-page or
 * write grant. Compare every INIT unit with the original admitted free pool;
 * a record with a valid CRC/SHA alone cannot expand that pool. */
static bool admission_valid(const struct ln_n58_context_policy *p,const uint8_t *d,
    const uint8_t *e,const void *unit,bool wire){
    const uint8_t adm_magic[]={'L','N','N','4','A','D','M','1'};
    unsigned count=ln_read_le32(e+60),units=ln_read_le32(d+60);
    if(p->recovery.banks!=4u||ln_read_le32(d+20)!=LN_N58_CONTEXT_INIT||
       units>LN_N58_CONTEXT_INIT_UNITS||!equal(e,adm_magic,8)||
       ln_read_le32(e+8)!=1u||ln_read_le32(e+12)!=1024u||
       !ln_read_le32(e+16)||ln_read_le32(e+16)==UINT32_MAX||
       !ln_read_le32(e+20)||ln_read_le32(e+20)==UINT32_MAX||
       ln_read_le32(e+24)!=4u||ln_read_le32(e+28)!=p->recovery.blocks||
       (ln_read_le32(e+32)!=4224u&&ln_read_le32(e+32)!=4314u)||
       ln_read_le32(e+36)!=p->usable||ln_read_le32(e+40)!=512u||
       ln_read_le32(e+44)!=(p->usable-23u)*512u||
       ln_read_le32(e+48)!=ln_read_le32(d+52)||ln_read_le32(e+52)>=p->usable*512u||
       ln_read_le32(e+56)!=ln_read_le32(d+56)||count<8u||count>20u||
       !equal(e+64,d+64,6)||!padding(e,70,72)||!padding(e,76,80)||
       !equal(e+80,d+176,32)||!identity(e+112)||!identity(e+144)||
       !equal(e+176,d+208,128)||!equal(e+304,d+336,128)||
       ln_read_le32(e+1020)!=ln_crc32(e,1020))return false;
    uint8_t sha[32];hash(e,1024,sha);if(!equal(sha,d+464,32))return false;
    for(unsigned ce=0;ce<4;ce++){
        unsigned vr=ln_read_le32(e+432+4u*ce),fr=ln_read_le32(e+448+4u*ce);
        if((e[72+ce]!=13u&&e[72+ce]!=26u)||
           (e[72+ce]==26u&&ln_read_le32(e+32)!=4314u)||
           vr<128u||vr>=p->recovery.blocks*128u||(vr&7u)||
           fr<128u||fr>=p->recovery.blocks*128u)return false;
    }
    for(unsigned n=0;n<count;n++){
        const uint8_t *u=e+464+12u*n;unsigned vb=ln_read_le16(u);
        if(!vb||vb>=p->usable||u[2]||u[3]||(n&&ln_read_le16(u-12)>=vb))return false;
        for(unsigned j=0;j<3;j++)if(vb==ln_read_le16(d+64+2u*j))return false;
        for(unsigned ce=0;ce<4;ce++){
            unsigned pb=ln_read_le16(u+4+2u*ce);
            if(!pb||pb>=p->recovery.blocks)return false;
            for(unsigned before=0;before<n;before++)
                if(pb==ln_read_le16(e+468+12u*before+2u*ce))return false;
        }
    }
    if(!padding(e,464+12u*count,1020))return false;
    for(unsigned n=0;n<units;n++){
        struct ln_n58_context_unit u;bool found=false;
        if(wire)get((const uint8_t *)unit+8u*n,&u);
        else u=((const struct ln_n58_context_unit *)unit)[n];
        for(unsigned j=0;j<count;j++){
            const uint8_t *v=e+464+12u*j;
            if(u.virtual_block==ln_read_le16(v)&&u.ce<4u&&
               u.block==ln_read_le16(v+4+2u*u.ce))found=true;
        }
        if(!found)return false;
    }
    return true;
}
static bool wire_valid(const struct ln_n58_context_policy *p,const uint8_t *d){
    if(!ln_n58_context_policy_valid(p)||!separate(p,sizeof(*p),d,4096)||
       !((equal(d,magic,8)&&ln_read_le32(d+8)==1u)||
         (equal(d,magic2,8)&&ln_read_le32(d+8)==2u))||ln_read_le32(d+12)!=512u||
       ln_read_le32(d+16)!=4096u)return false;
    unsigned kind=ln_read_le32(d+20),count=ln_read_le32(d+60);
    if((kind!=LN_N58_CONTEXT_INIT&&kind!=LN_N58_CONTEXT_DRAIN)||
       ln_read_le32(d+24)!=p->recovery.wal_abi||ln_read_le32(d+28)!=p->recovery.banks||
       ln_read_le32(d+32)!=p->recovery.blocks||ln_read_le32(d+36)!=p->usable||
       ln_read_le32(d+40)!=p->recovery.image_bytes||ln_read_le32(d+44)!=p->media_first_page||
       ln_read_le32(d+48)!=p->media_pages||!ln_read_le32(d+52)||ln_read_le32(d+52)==UINT32_MAX||
       !ln_read_le32(d+56)||ln_read_le32(d+56)==UINT32_MAX||d[70]!=255u||d[71]!=255u||
       ln_read_le32(d+72)!=128u||ln_read_le32(d+76)!=4096u||
       !equal(d+80,p->recovery.installation_id,32)||!equal(d+112,p->recovery.mount_nonce,32)||
       !equal(d+144,p->recovery.image_sha256,32)||!identity(d+176)||!identity(d+464)||
       !count||count>LN_N58_CONTEXT_UNITS||ln_read_le32(d+4092)!=ln_crc32(d,4092))return false;
    for(unsigned n=0;n<4;n++){
        if(n<p->recovery.banks){if(!identity(d+208+32u*n)||!identity(d+336+32u*n))return false;}
        else for(unsigned j=0;j<32;j++)if(d[208+32u*n+j]!=255u||d[336+32u*n+j]!=255u)return false;
    }
    for(unsigned n=496;n<512;n++)if(d[n]!=255u)return false;
    if(ln_read_le32(d+8)==2u){
        if(count>LN_N58_CONTEXT_INIT_UNITS||
           !padding(d,512+8u*count,LN_N58_CONTEXT_ADMISSION_OFFSET)||
           !padding(d,LN_N58_CONTEXT_ADMISSION_OFFSET+LN_N58_CONTEXT_ADMISSION_BYTES,4092)||
           !admission_valid(p,d,d+LN_N58_CONTEXT_ADMISSION_OFFSET,d+512,true))return false;
    }else if(!padding(d,512+8u*count,4092))return false;
    uint16_t c[3];for(unsigned n=0;n<3;n++)c[n]=ln_read_le16(d+64+2u*n);
    return controls_valid(p,c)&&units_valid(p,kind,c,d+512,count,true);
}
bool ln_n58_context_encode(const struct ln_n58_context_policy *p,const struct ln_n58_context_plan *v,uint8_t *out){
    if(!ln_n58_context_policy_valid(p)||!separate(p,sizeof(*p),v,sizeof(*v))||((uintptr_t)v&3u)||
       !separate(p,sizeof(*p),out,4096)||!separate(v,sizeof(*v),out,4096)||
       (v->kind!=LN_N58_CONTEXT_INIT&&v->kind!=LN_N58_CONTEXT_DRAIN)||
       v->reserved||!v->control_usn||v->control_usn==UINT32_MAX||!v->data_sequence||v->data_sequence==UINT32_MAX||
       !v->units||v->units>LN_N58_CONTEXT_UNITS||((uintptr_t)v->unit&3u)||
       !separate(v->unit,v->units*8u,p,sizeof(*p))||!separate(v->unit,v->units*8u,v,sizeof(*v))||
       !separate(v->unit,v->units*8u,out,4096)||!controls_valid(p,v->controls)||
       !identity(v->legacy_sha256)||!identity(v->admission_sha256)||
       !units_valid(p,v->kind,v->controls,v->unit,v->units,false))return false;
    if(v->admission_record&&
       (v->kind!=LN_N58_CONTEXT_INIT||v->units>LN_N58_CONTEXT_INIT_UNITS||
        !separate(v->admission_record,1024,p,sizeof(*p))||
        !separate(v->admission_record,1024,v,sizeof(*v))||
        !separate(v->admission_record,1024,v->unit,v->units*8u)||
        !separate(v->admission_record,1024,out,4096)))return false;
    for(unsigned n=0;n<p->recovery.banks;n++)if(!identity(v->vfl_sha256[n])||!identity(v->factory_sha256[n]))return false;
    /* Validate schema2 before changing output, using only the binding header
     * on the stack, not a recursive4096-byte candidate record. */
    if(v->admission_record){
        uint8_t header[496]={0};
        ln_write_le32(header+20,v->kind);ln_write_le32(header+52,v->control_usn);
        ln_write_le32(header+56,v->data_sequence);ln_write_le32(header+60,v->units);
        for(unsigned n=0;n<3;n++)ln_write_le16(header+64+2u*n,v->controls[n]);
        for(unsigned n=0;n<32;n++){
            header[176+n]=v->legacy_sha256[n];header[464+n]=v->admission_sha256[n];
        }
        for(unsigned ce=0;ce<4;ce++)for(unsigned n=0;n<32;n++){
            header[208+32u*ce+n]=v->vfl_sha256[ce][n];header[336+32u*ce+n]=v->factory_sha256[ce][n];
        }
        if(!admission_valid(p,header,v->admission_record,v->unit,false))return false;
    }
    for(unsigned n=0;n<4096;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=(v->admission_record?magic2:magic)[n];
    const uint32_t words[]={v->admission_record?2u:1u,512,4096,v->kind,p->recovery.wal_abi,p->recovery.banks,p->recovery.blocks,
        p->usable,p->recovery.image_bytes,p->media_first_page,p->media_pages,v->control_usn,v->data_sequence,v->units};
    for(unsigned n=0;n<14;n++)ln_write_le32(out+8+4u*n,words[n]);
    for(unsigned n=0;n<3;n++)ln_write_le16(out+64+2u*n,v->controls[n]);
    ln_write_le32(out+72,128);ln_write_le32(out+76,4096);
    const uint8_t *ids[]={p->recovery.installation_id,p->recovery.mount_nonce,p->recovery.image_sha256,v->legacy_sha256};
    for(unsigned n=0;n<4;n++)for(unsigned j=0;j<32;j++)out[80+32u*n+j]=ids[n][j];
    for(unsigned n=0;n<p->recovery.banks;n++)for(unsigned j=0;j<32;j++){
        out[208+32u*n+j]=v->vfl_sha256[n][j];out[336+32u*n+j]=v->factory_sha256[n][j];
    }
    for(unsigned j=0;j<32;j++)out[464+j]=v->admission_sha256[j];
    for(unsigned n=0;n<v->units;n++){
        const struct ln_n58_context_unit *u=v->unit+n;uint8_t *d=out+512+8u*n;
        ln_write_le16(d,u->block);ln_write_le16(d+2,u->virtual_block);d[4]=u->ce;d[5]=u->role;d[6]=d[7]=0;
    }
    if(v->admission_record)for(unsigned n=0;n<1024;n++)
        out[LN_N58_CONTEXT_ADMISSION_OFFSET+n]=v->admission_record[n];
    ln_write_le32(out+4092,ln_crc32(out,4092));return true;
}
bool ln_n58_context_validate(const struct ln_n58_context_policy *p,const uint8_t *d,const uint8_t *expected){
    if(!separate(p,sizeof(*p),expected,32)||!separate(d,4096,expected,32)||!identity(expected)||!wire_valid(p,d))return false;
    uint8_t digest[32];hash(d,4096,digest);return equal(digest,expected,32);
}
bool ln_n58_context_original_admission(const struct ln_n58_context_policy *p,const uint8_t *d,const uint8_t *expected){
    return ln_n58_context_validate(p,d,expected)&&ln_read_le32(d+8)==2u;
}
bool ln_n58_context_prepare_close(const struct ln_n58_recovery_root *open,const uint8_t *head_sha256,
    const uint8_t *context,struct ln_n58_recovery_root *closed){
    if(!separate(open,sizeof(*open),closed,sizeof(*closed))||
       !separate(head_sha256,32,closed,sizeof(*closed))||!separate(context,4096,closed,sizeof(*closed))||
       ((uintptr_t)closed&7u)||!identity(head_sha256)||
       open->state.phase!=LN_N58_JOURNAL_ROOT_STABLE||open->state.generation>=UINT64_MAX-1u||
       open->state.boot.attempt_pending)return false;

    unsigned kind;
    if(open->native_ownership==LN_N58_RECOVERY_NATIVE_INITIAL)kind=LN_N58_CONTEXT_INIT;
    else if(open->native_ownership==LN_N58_RECOVERY_NATIVE_DRAIN)kind=LN_N58_CONTEXT_DRAIN;
    else return false;
    struct ln_n58_context_policy policy;
    if(!ln_n58_context_policy_from_root(open,&policy)||
       !ln_n58_context_validate(&policy,context,open->state.context_sha256)||
       ln_read_le32(context+20)!=kind||ln_read_le32(context+52)!=open->state.control_usn||
       ln_read_le32(context+56)!=open->state.data_sequence||
       !equal(context+208,(const uint8_t *)open->state.vfl_sha256,128)||
       !equal(context+336,(const uint8_t *)open->state.factory_sha256,128))return false;
    for(unsigned n=0;n<3;n++)if(ln_read_le16(context+64+2u*n)!=open->state.controls[n])return false;

    /* Closing transfers the mapping. It carries forward both OS images and
     * the durable Boot state, including the confirmed and candidate slots. */
    *closed=*open;
    closed->state.generation++;
    closed->state.flags=0;
    closed->state.mount_generation=0;
    closed->map_schema=0;
    closed->map=(struct ln_n58_recovery_reference){0};
    closed->native_ownership=LN_N58_RECOVERY_NATIVE_CLOSED;
    const uint8_t domain[8]={'L','N','N','4',kind==LN_N58_CONTEXT_INIT?'I':'D','C','L','1'};
    struct ln_sha256 hash;
    ln_sha256_init(&hash);
    ln_sha256_update(&hash,domain,sizeof domain);
    ln_sha256_update(&hash,head_sha256,32);
    ln_sha256_finish(&hash,closed->state.operation_id);
    for(unsigned n=0;n<32;n++){
        closed->state.mount_nonce[n]=0;
        closed->state.previous_sha256[n]=head_sha256[n];
        closed->state.context_sha256[n]=context[176+n];
        closed->state.semantic_id[n]=closed->state.operation_id[n];
    }
    return true;
}
bool ln_n58_context_frame_encode(const struct ln_n58_context_policy *p,const uint8_t *d,unsigned member,unsigned index,uint8_t *out){
    if(member>=3u||index>=3u||!separate(p,sizeof(*p),out,1536)||!separate(d,4096,out,1536)||!wire_valid(p,d))return false;
    unsigned offset=index*1404u,count=4096u-offset;if(count>1404u)count=1404u;
    for(unsigned n=0;n<1536;n++)out[n]=255;
    for(unsigned n=0;n<8;n++)out[n]=frame_magic[n];
    const unsigned words[]={1,1536,member,index,3,4096};for(unsigned n=0;n<6;n++)ln_write_le32(out+8+4u*n,words[n]);
    hash(d,4096,out+32);
    for(unsigned n=0;n<32;n++){out[64+n]=p->recovery.installation_id[n];out[96+n]=p->recovery.mount_nonce[n];}
    for(unsigned n=0;n<count;n++)out[128+n]=d[offset+n];
    ln_write_le32(out+1532,ln_crc32(out,1532));return true;
}
bool ln_n58_context_frame_decode(const struct ln_n58_context_policy *p,const uint8_t *expected,const uint8_t *frame,
    unsigned member,unsigned index,uint8_t *out,unsigned *copied){
    const void *v[]={p,expected,frame,out,copied};const unsigned sizes[]={sizeof(*p),32,1536,1404,sizeof(*copied)};
    for(unsigned a=0;a<5;a++)for(unsigned b=0;b<a;b++)if(!separate(v[a],sizes[a],v[b],sizes[b]))return false;
    if(!ln_n58_context_policy_valid(p)||((uintptr_t)copied&3u)||!identity(expected)||member>=3u||index>=3u||
       !equal(frame,frame_magic,8)||ln_read_le32(frame+8)!=1u||ln_read_le32(frame+12)!=1536u||
       ln_read_le32(frame+16)!=member||ln_read_le32(frame+20)!=index||ln_read_le32(frame+24)!=3u||
       ln_read_le32(frame+28)!=4096u||!equal(frame+32,expected,32)||
       !equal(frame+64,p->recovery.installation_id,32)||!equal(frame+96,p->recovery.mount_nonce,32)||
       ln_read_le32(frame+1532)!=ln_crc32(frame,1532))return false;
    unsigned offset=index*1404u,count=4096u-offset;if(count>1404u)count=1404u;
    for(unsigned n=128u+count;n<1532;n++)if(frame[n]!=255u)return false;
    for(unsigned n=0;n<count;n++)out[n]=frame[128+n];
    *copied=count;return true;
}
