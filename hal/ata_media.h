#ifndef LINNET_ATA_MEDIA_H
#define LINNET_ATA_MEDIA_H
#include "hal/api/ata.h"

static inline bool ln_ata_text_matches(const char *field,const char *value) {
    unsigned at=0;while(value[at]&&field[at]==value[at])at++;
    return !field[at]&&!value[at];
}

static inline bool ln_ata_iflash_family(const char *model){
    static const char vendor[]="iflash";
    for(unsigned i=0;i<sizeof vendor-1u;++i)
        if((model[i]|0x20)!=vendor[i])return false;
    return !model[6]||model[6]=='-'||model[6]==' ';
}

/* Return true for drive-reported media or a validated iFlash adapter. The
 * PortalPlayer rail policy distinguishes these from legacy model fallbacks. */
static inline bool ln_ata_classify_media(struct ln_ata_info *info,uint16_t word217,bool iflash) {
    if(iflash||word217==1u||ln_ata_iflash_family(info->model)){
        info->rotation_rpm=0;info->media_kind=LN_ATA_MEDIA_SOLID_STATE;
        /* A family name identifies flash, but cannot grant controller quirks
         * or permission to remove power from an unverified adapter. */
        return iflash||word217==1u;
    }
    info->rotation_rpm=word217>=0x401u&&word217!=0xffffu?word217:0u;
    info->media_kind=info->rotation_rpm?LN_ATA_MEDIA_ROTATING:LN_ATA_MEDIA_UNKNOWN;
    if(info->media_kind!=LN_ATA_MEDIA_UNKNOWN)return true;
#if defined(LINNET_TARGET_NANO1G_A1137)
    info->media_kind=LN_ATA_MEDIA_SOLID_STATE;
#elif !defined(LINNET_SRAM_MONITOR)
    /* Older drives can omit word 217. Match exact models, including the RPM
     * classes in Samsung's Spinpoint N2A/N2B and N3A product guides. */
    static const struct {const char *model;uint16_t rpm;} drives[]={
        {"SAMSUNG HS081HA",3600},{"SAMSUNG HS12YHA",3600},
        {"SAMSUNG HS081HB",4200},{"SAMSUNG HS083HB",4200},{"SAMSUNG HS161JB",4200},
        {"HTC426030G5CE00",4200},
        {"TOSHIBA MK2004GAL",4200},{"TOSHIBA MK2006GAL",4200},
        {"TOSHIBA MK3006GAL",4200},{"TOSHIBA MK3008GAL",4200},
        {"TOSHIBA MK4004GAH",4200},{"TOSHIBA MK4006GAH",4200},
        {"TOSHIBA MK6006GAH",4200},{"TOSHIBA MK6008GAH",4200},
        {"TOSHIBA MK8010GAH",4200},{"TOSHIBA MK1231GAL",4200},
        {"TOSHIBA MK1634GAL",4200}
    };
    for(unsigned i=0;i<sizeof drives/sizeof drives[0];++i){
        if(ln_ata_text_matches(info->model,drives[i].model)){
            info->media_kind=LN_ATA_MEDIA_ROTATING;
            info->rotation_rpm=drives[i].rpm;
            break;
        }
    }
#endif
    return false;
}

#if defined(LINNET_IMAGE_OS) && !defined(LINNET_TARGET_NANO1G_A1137)
enum ln_ata_log_transport {LN_ATA_LOG_NONE,LN_ATA_LOG_GPL,LN_ATA_LOG_SMART};

static inline enum ln_ata_log_transport ln_ata_probe_rotating(const uint16_t id[256],
                                                              const struct ln_ata_info *info){
    if(info->media_kind!=LN_ATA_MEDIA_UNKNOWN||(id[217]!=0&&id[217]!=0xffffu)||
       (id[0]&0x8004u)||info->compact_flash||(id[83]&0xc004u)==0x4004u)return LN_ATA_LOG_NONE;
    if((id[84]&0xc020u)==0x4020u)return LN_ATA_LOG_GPL;
    /* Use SMART logging only if the device already has SMART enabled. */
    if((id[84]&0xc001u)==0x4001u&&(id[83]&0xc000u)==0x4000u&&
       (id[87]&0xc000u)==0x4000u&&(id[82]&id[85]&1u))return LN_ATA_LOG_SMART;
    return LN_ATA_LOG_NONE;
}

static inline bool ln_ata_lists_stats(const uint16_t directory[256],enum ln_ata_log_transport transport){
    /* Directory entry 04h gives the number of Device Statistics pages. */
    return transport!=LN_ATA_LOG_NONE&&directory[0]==1u&&
        (transport==LN_ATA_LOG_GPL?directory[4]:(directory[4]&255u))>=4u;
}

static inline bool ln_ata_lists_rotating(const uint16_t page[256]){
    if(page[0]!=1u||page[1]!=0u||(page[4]>>8)!=0u)return false;
    uint32_t count=page[4]&255u;
    uint32_t previous=0;
    bool listed=false;
    for(uint32_t byte=10u;byte<9u+count;++byte){
        uint32_t id=(page[byte/2u]>>((byte&1u)*8u))&255u;
        if(id<=previous)return false;
        if(id==3u)listed=true;
        previous=id;
    }
    return listed;
}

static inline bool ln_ata_has_spindle_stats(const uint16_t page[256]){
    if(page[0]!=1u||page[1]!=3u)return false;
    /* ACS-3 A.5.6: spindle hours, head flying hours and head load events.
     * Accept a nonzero raw count only when the device marks it supported and valid. */
    for(uint32_t word=4u;word<=12u;word+=4u)
        if((page[word+3u]&0xe000u)==0xc000u&&(page[word]||page[word+1u]))return true;
    return false;
}
#endif
#endif
