#ifndef LINNET_ATA_MEDIA_H
#define LINNET_ATA_MEDIA_H
#include "hal/api/ata.h"

static inline bool ln_ata_text_matches(const char *field,const char *value) {
    unsigned at=0;while(value[at]&&field[at]==value[at])at++;
    return !field[at]&&!value[at];
}

/* Return true for drive-reported media or a validated iFlash adapter. The
 * PortalPlayer rail policy distinguishes these from legacy model fallbacks. */
static inline bool ln_ata_classify_media(struct ln_ata_info *info,uint16_t word217,bool iflash) {
    info->rotation_rpm=word217>=0x401u&&word217!=0xffffu?word217:0u;
    info->media_kind=iflash||word217==1u?LN_ATA_MEDIA_SOLID_STATE:
        info->rotation_rpm?LN_ATA_MEDIA_ROTATING:LN_ATA_MEDIA_UNKNOWN;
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
#endif
