#if defined(LINNET_IMAGE_BOOT)
bool ln_lcd_boot(void)
{
    static const char lines[7][24]={"LINNET",LINNET_BOOT_MODEL_TEXT,"STARTING"};
    return draw_text(lines);
}
bool ln_lcd_boot_apple(void)
{
    static const char lines[7][24]={"APPLE IPOD SOFTWARE","","STARTING"};
    return draw_text(lines);
}
bool ln_lcd_boot_menu(uint32_t available,uint32_t selected,bool starting)
{
    char lines[7][24]={"CHOOSE STARTUP","","","","WHEEL: CHOOSE",
        "CENTER: START","DEFAULT IN 30 SEC"};
    if(starting){
        const char *name=selected==3u?"APPLE SOFTWARE":selected==2u?"ROCKBOX":"LINNET";
        const char *prefix="STARTING ";uint32_t at=0;
        while(prefix[at]){lines[2][at]=prefix[at];++at;}
        for(uint32_t i=0;name[i];++i)lines[2][at+i]=name[i];
        for(uint32_t row=4u;row<7u;++row)lines[row][0]=0;
    }else if(!available){
        const char *message="CHECKING STARTUP FILES";
        for(uint32_t i=0;message[i];++i)lines[2][i]=message[i];
    }else{
        uint32_t row=1u;
        static const char *names[3]={"LINNET","ROCKBOX","APPLE SOFTWARE"};
        for(uint32_t choice=1u;choice<=3u;++choice){
            if(!(available&(1u<<(choice-1u))))continue;
            lines[row][0]=choice==selected?'+':' ';
            lines[row][1]=' ';
            const char *name=names[choice-1u];
            for(uint32_t i=0;name[i];++i)lines[row][i+2u]=name[i];
            ++row;
        }
    }
    return draw_text(lines);
}
#endif
bool ln_lcd_fault(uint32_t reason,const uint8_t build_id[32])
{
    static const char hex[]="0123456789ABCDEF";
    char lines[7][24]={"LINNET STOPPED","CODE 00000000","BUILD 0000000000000000",
        "RESTARTING","MENU+CENTER: RESET","CENTER+PLAY: DISK"};
    for(uint32_t i=0;i<8u;++i)lines[1][5u+i]=hex[(reason>>(28u-i*4u))&15u];
    for(uint32_t i=0;i<8u;++i){lines[2][6u+i*2u]=hex[build_id[i]>>4];lines[2][7u+i*2u]=hex[build_id[i]&15u];}
    return draw_text(lines);
}
