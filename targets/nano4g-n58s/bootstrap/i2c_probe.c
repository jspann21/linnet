/* Bounded I2C0 register access for board bring-up. Uses Linnet's
 * existing S5L controller transaction design with Nano clock/pin facts.
 * PMU/status and accelerometer reads exclude event/filter-reset registers.
 * Writes are limited to saved temporary LED settings and the accelerometer's
 * saved CTRL1 sampling session; no generic register-write command is exposed. */
#include <stdint.h>
#include <stdbool.h>
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define IIC(o) REG(0x3c600000u+(o))
static unsigned budget;
static struct {bool active;unsigned phase;uint32_t gate1,gate4,pins2,pins3;} preparation;
bool ln_n58_i2c_preparation_active(void){return preparation.active;}
static bool ready(void){
    do{if(!budget)return false;budget--;}while(IIC(0x10));
    return true;
}
static bool complete(void){
    while(ready()){
        if(!(IIC(4)&0x20)||(IIC(0x20)&0x2100)){
            IIC(0x20)|=0x2100;return true;
        }
    }
    return false;
}
static bool start(unsigned slave,bool read){
    if(!ready())return false;IIC(0)=0x8f;
    if(!ready())return false;IIC(4)=read?0x80:0xc0;
    if(!ready())return false;IIC(12)=(slave<<1)|(read?1:0);
    if(!ready())return false;IIC(4)=read?0xb0:0xf0;
    return complete()&&!(IIC(4)&1);
}
static bool stop(void){
    if(!ready())return false;IIC(4)&=~0x20u;
    if(!ready())return false;IIC(0)=0x10;
    return complete();
}
static void put32(uint8_t *out,uint32_t n){for(unsigned i=0;i<4;i++)out[i]=(uint8_t)(n>>(8*i));}
static void transfer(unsigned slave,unsigned reg,unsigned count,int write_value,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','I','2','C','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    put32(out+8,64);
    if(write_value>=0){
        if(count!=1||write_value>255||!((slave==0x73&&(reg==0x30||reg==0x31))||
            ((slave==0x1c||slave==0x1d)&&reg==0x20)))return;
    }else if(!count||count>16||!((slave==0x73&&reg>=4&&reg+count<=0x40)||
       ((slave==0x1c||slave==0x1d)&&count==1&&
        (reg==0x0f||(reg>=0x20&&reg<=0x22)||reg==0x27||
         reg==0x29||reg==0x2b||reg==0x2d))))return;
    put32(out+12,count);for(unsigned n=0;n<16;n++)out[16+n]=255;
    uint32_t gate1=REG(0x3c50004cu),gate4=REG(0x3c50006cu),
        pins2=REG(0x3cf00040u),pins3=REG(0x3cf00060u);
    put32(out+40,gate1);put32(out+44,gate4);
    REG(0x3c50004cu)=gate1&~(1u<<4);REG(0x3c50006cu)=gate4&~(1u<<11);
    REG(0x3cf00040u)=(pins2&0x0fffffffu)|0x20000000u;
    REG(0x3cf00060u)=(pins3&~15u)|2u;
    budget=20000;
    uint32_t status=2,restored=0;
    uint32_t con=0,stat=0,address=0,source=0,extra=0;bool saved=false;
    if(!ready())goto cleanup;
    con=IIC(0);stat=IIC(4);address=IIC(8);source=IIC(0x14);extra=IIC(0x18);saved=true;
    put32(out+32,con);put32(out+36,stat);put32(out+48,source);
    if(stat&0x20)goto cleanup;
    IIC(8)=0x40;if(!ready())goto cleanup;
    IIC(0x14)=0;if(!ready())goto cleanup; /* PCLK source, slow /32 /16 divider */
    IIC(0x18)=0;if(!ready())goto cleanup;
    IIC(4)=0x80;if(!ready())goto cleanup;
    IIC(0)=0;if(!ready())goto cleanup;
    IIC(0x20)=0x3f00;
    status=3;if(!start(slave,false))goto cleanup;
    status=4;if(!ready())goto cleanup;
    IIC(12)=reg;
    for(volatile unsigned n=0;n<1000;n++){}
    if(!ready())goto cleanup;IIC(0)=IIC(0);
    if(!complete()||(IIC(4)&1))goto cleanup;
    if(write_value>=0){
        status=4;if(!ready())goto cleanup;IIC(12)=(unsigned)write_value;
        for(volatile unsigned n=0;n<1000;n++){}
        if(!ready())goto cleanup;IIC(0)=IIC(0);
        if(!complete()||(IIC(4)&1))goto cleanup;
        out[16]=(uint8_t)write_value;status=1;goto cleanup;
    }
    status=5;if(!stop()||!start(slave,true))goto cleanup;
    for(unsigned n=0;n<count;n++){
        if(!ready())goto cleanup;
        uint32_t control=IIC(0);
        IIC(0)=n+1<count?control|0x80u:control&~0x80u;
        if(!complete())goto cleanup;
        out[16+n]=(uint8_t)IIC(12);
    }
    status=1;
cleanup:
    if(saved){
        put32(out+60,IIC(4));budget=20000;
        if(!(stat&0x20)){
            bool stopped=stop();if(ready())IIC(4)=0;
            if(ready())IIC(8)=address;
            if(ready())IIC(0x14)=source;
            if(ready())IIC(0x18)=extra;
            if(ready())IIC(0)=con&~0x10u;
            if(ready())IIC(4)=stat&0xd0u;
            if(stopped&&IIC(8)==address&&IIC(0x14)==source&&IIC(0x18)==extra)restored|=16;
        }else restored|=16;
    }
    REG(0x3cf00040u)=pins2;if(REG(0x3cf00040u)==pins2)restored|=1;
    REG(0x3cf00060u)=pins3;if(REG(0x3cf00060u)==pins3)restored|=2;
    REG(0x3c50006cu)=gate4;if(REG(0x3c50006cu)==gate4)restored|=8;
    REG(0x3c50004cu)=gate1;if(REG(0x3c50004cu)==gate1)restored|=4;
    put32(out+52,restored);if(status==1&&restored!=31)status=6;
    put32(out+8,status);
}
void ln_n58_i2c_probe(unsigned slave,unsigned reg,unsigned count,uint8_t out[64]){
    transfer(slave,reg,count,-1,out);
}
static struct {bool active;unsigned address;uint8_t control;} motion;
bool ln_n58_motion_active(void){return motion.active;}
static bool motion_io(unsigned reg,int value,uint8_t *data){
    uint8_t raw[64];transfer(motion.address,reg,1,value,raw);
    if(raw[8]!=1||raw[52]!=31)return false;
    if(data)*data=raw[16];return true;
}
void ln_n58_motion_probe(unsigned action,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','A','C','C','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    unsigned status=64;
    if(action==3){status=1;goto done;}
    if(action==2){
        status=1;
        if(motion.active){
            uint8_t restored;status=5;
            if(motion_io(0x20,motion.control,0)&&motion_io(0x20,-1,&restored)&&restored==motion.control){
                motion.active=false;status=1;
            }
        }
        goto done;
    }
    if(!action){
        if(motion.active)goto done;
        unsigned count=0;uint8_t raw[64];
        for(unsigned address=0x1c;address<=0x1d;address++){
            transfer(address,0x0f,1,-1,raw);
            if(raw[8]==1&&raw[52]==31&&raw[16]==0x3b){motion.address=address;count++;}
        }
        status=2;if(count!=1)goto done;
        uint8_t second,filter,interrupt;
        if(!motion_io(0x0f,-1,&second)||second!=0x3b||
           !motion_io(0x20,-1,&motion.control)||!motion_io(0x21,-1,&filter)||
           !motion_io(0x22,-1,&interrupt))goto done;
        /* ST LIS302DL tables 18..25: use normal 100 Hz, +/-2 g, XYZ.
         * Preserve CTRL1; refuse filters, self-test or interrupt routing.
         * No calibration, filter-reset or interrupt-source register access. */
        status=64;if((motion.control!=7&&motion.control!=0x47)||filter||interrupt)goto done;
        motion.active=true;status=3;
        if(!motion_io(0x20,0x47,0)||!motion_io(0x20,-1,&second)||second!=0x47)goto done;
        status=1;goto done;
    }
    if(action==1&&motion.active){
        uint8_t sample_status,x,y,z;status=4;
        if(!motion_io(0x27,-1,&sample_status)||!motion_io(0x29,-1,&x)||
           !motion_io(0x2b,-1,&y)||!motion_io(0x2d,-1,&z))goto done;
        out[24]=sample_status;out[25]=x;out[26]=y;out[27]=z;status=1;
    }
done:
    put32(out+8,status);put32(out+12,motion.active?1:0);
    put32(out+16,motion.address);put32(out+20,motion.control);
}
void ln_n58_i2c_prepare(unsigned action,uint8_t out[64]){
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','I','P','R','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    unsigned status=64,restored=0;
    if(action==7){status=1;goto done;}
    if(!action){
        if(preparation.active)goto done;
        preparation.gate1=REG(0x3c50004cu);preparation.gate4=REG(0x3c50006cu);
        preparation.pins2=REG(0x3cf00040u);preparation.pins3=REG(0x3cf00060u);
        preparation.phase=0;preparation.active=true;status=1;goto done;
    }
    if(action==6){
        if(!preparation.active){status=1;goto done;}
        REG(0x3cf00060u)=preparation.pins3;if(REG(0x3cf00060u)==preparation.pins3)restored|=1;
        REG(0x3cf00040u)=preparation.pins2;if(REG(0x3cf00040u)==preparation.pins2)restored|=2;
        REG(0x3c50006cu)=preparation.gate4;if(REG(0x3c50006cu)==preparation.gate4)restored|=4;
        REG(0x3c50004cu)=preparation.gate1;if(REG(0x3c50004cu)==preparation.gate1)restored|=8;
        status=restored==15?1:6;if(status==1)preparation.active=false;goto done;
    }
    if(!preparation.active||action!=preparation.phase+1||action>5)goto done;
    switch(action){
    case 1:REG(0x3c50004cu)=preparation.gate1&~(1u<<4);break;
    case 2:REG(0x3c50006cu)=preparation.gate4&~(1u<<11);break;
    case 3:REG(0x3cf00040u)=(preparation.pins2&0x0fffffffu)|0x20000000u;break;
    case 4:REG(0x3cf00060u)=(preparation.pins3&~15u)|2u;break;
    case 5:{
        static const uint8_t offsets[]={0,4,8,0x10,0x14,0x18,0x20};
        for(unsigned n=0;n<7;n++)put32(out+24+n*4,IIC(offsets[n]));
        break;
    }
    }
    preparation.phase=action;status=1;
done:
    put32(out+8,status);put32(out+12,preparation.active?1:0);
    put32(out+16,preparation.phase);put32(out+20,restored);
}
static bool led_saved;
static uint8_t led_before[2];
bool ln_n58_backlight_active(void){return led_saved;}
static bool led_io(unsigned reg,int value,uint8_t out[64]){
    transfer(0x73,reg,value<0?2:1,value,out);
    return out[8]==1;
}
void ln_n58_backlight_probe(unsigned action,uint8_t out[64]){
    uint8_t raw[64];unsigned status=64;
    for(unsigned n=0;n<64;n++)out[n]=0;
    static const uint8_t magic[]={'L','N','N','4','L','E','D','1'};
    for(unsigned n=0;n<8;n++)out[n]=magic[n];
    if(action==3||(action==2&&!led_saved)){status=1;goto done;}
    if(action>2)goto done;
    status=2;if(!led_io(0x30,-1,raw))goto done;
    out[18]=raw[16];out[19]=raw[17];
    if(!action){status=1;goto done;}
    if(action==1){
        status=64;if(led_saved||(raw[17]&~3u))goto done;
        led_before[0]=raw[16];led_before[1]=raw[17];led_saved=true;
        status=3;
        if(!led_io(0x30,32,raw)||!led_io(0x31,3,raw))goto restore;
        if(!led_io(0x30,-1,raw)||raw[16]!=32||raw[17]!=3)goto restore;
        out[18]=raw[16];out[19]=raw[17];status=1;goto done;
    }
    if(!led_saved){status=1;goto done;}
restore:
    {
        bool control=led_io(0x31,led_before[1],raw);
        bool level=led_io(0x30,led_before[0],raw);
        bool read=led_io(0x30,-1,raw);
        if(read){out[18]=raw[16];out[19]=raw[17];}
        if(control&&level&&read&&raw[16]==led_before[0]&&raw[17]==led_before[1]){
            led_saved=false;if(action==2)status=1;
        }else status=4;
    }
done:
    put32(out+8,status);put32(out+12,led_saved?1:0);
    out[16]=led_before[0];out[17]=led_before[1];
}
