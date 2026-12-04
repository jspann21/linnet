/* Owned native I2C0 engine. N58 pin/gate/controller facts were qualified by
 * bootstrap/i2c_probe.c; Timer E replaces CPU-count timing. Peripheral and
 * pin state is restored after each transaction, so LCD/I2C share GPIO group 3
 * without replacing each other's fields. No S5L8702 clock/pin aliases. */
#include "i2c.h"
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define IIC(o) REG(0x3c600000u+(o))
#define APB_GATE (1u<<4)
#define SOURCE_GATE (1u<<11)
static struct ln_s5l8720_i2c_status state;
static struct {
    bool active,saved,configured;
    uint32_t gate1,gate4,pins2,pins3,control,status,address,source,extra;
} owner;
static uint32_t deadline,budget;
static bool alive(void){
    if(!budget)return false;
    budget--;return (int32_t)(ln_s5l8720_time_us()-deadline)<0;
}
static bool ready(void){
    while(IIC(0x10))if(!alive())return false;
    return alive();
}
static bool complete(void){
    while(ready()){
        if(!(IIC(4)&0x20u)||(IIC(0x20)&0x2100u)){
            IIC(0x20)|=0x2100u;return true;
        }
    }
    return false;
}
static bool start(uint8_t slave,bool read){
    if(!ready())return false;IIC(0)=0x8f;
    if(!ready())return false;IIC(4)=read?0x80:0xc0;
    if(!ready())return false;IIC(12)=((uint32_t)slave<<1)|(read?1u:0u);
    if(!ready())return false;IIC(4)=read?0xb0:0xf0;
    return complete()&&!(IIC(4)&1u);
}
static bool stop(void){
    if(!ready())return false;IIC(4)&=~0x20u;
    if(!ready())return false;IIC(0)=0x10;
    return complete();
}
static bool send(uint8_t byte){
    if(!ready())return false;IIC(12)=byte;
    if(!ln_s5l8720_delay_us(100)||!ready())return false;
    IIC(0)=IIC(0);return complete()&&!(IIC(4)&1u);
}
bool ln_s5l8720_i2c_active(void){return owner.active;}
bool ln_s5l8720_i2c_recover(void){
    if(!owner.active)return true;
    state.phase=3;state.restore_mask=0;
    REG(0x3c50004cu)&=~APB_GATE;REG(0x3c50006cu)&=~SOURCE_GATE;
    ln_arm1176_barrier();
    deadline=ln_s5l8720_time_us()+2000u;budget=100000u;
    if(owner.configured){
        if(!stop()||!ready()){state.phase=4;return false;}
        IIC(4)=0;
        if(!ready())goto failed;IIC(8)=owner.address;
        if(!ready())goto failed;IIC(0x14)=owner.source;
        if(!ready())goto failed;IIC(0x18)=owner.extra;
        if(!ready())goto failed;IIC(0)=owner.control&~0x10u;
        if(!ready())goto failed;IIC(4)=owner.status&0xd0u;
        if(IIC(8)!=owner.address||IIC(0x14)!=owner.source||IIC(0x18)!=owner.extra)goto failed;
    }
    state.restore_mask|=16;
    REG(0x3cf00040u)=(REG(0x3cf00040u)&0x0fffffffu)|(owner.pins2&0xf0000000u);
    REG(0x3cf00060u)=(REG(0x3cf00060u)&~15u)|(owner.pins3&15u);
    if(((REG(0x3cf00040u)^owner.pins2)&0xf0000000u)==0)state.restore_mask|=1;
    if(((REG(0x3cf00060u)^owner.pins3)&15u)==0)state.restore_mask|=2;
    if((state.restore_mask&3u)!=3u)goto failed;
    REG(0x3c50006cu)=(REG(0x3c50006cu)&~SOURCE_GATE)|(owner.gate4&SOURCE_GATE);
    REG(0x3c50004cu)=(REG(0x3c50004cu)&~APB_GATE)|(owner.gate1&APB_GATE);
    if(((REG(0x3c50006cu)^owner.gate4)&SOURCE_GATE)==0)state.restore_mask|=8;
    if(((REG(0x3c50004cu)^owner.gate1)&APB_GATE)==0)state.restore_mask|=4;
    if(state.restore_mask!=31)goto failed;
    owner=(__typeof__(owner)){0};state.phase=0;return true;
failed:
    state.phase=4;return false;
}
static bool transact(uint8_t slave,uint8_t reg,uint8_t *out,const uint8_t *data,uint32_t bytes){
    if(slave>0x7f||!bytes||bytes>32u||(!out&&!data)||owner.active)return false;
    state.error=65;
    if(!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init())return false;
    uint32_t began=ln_s5l8720_time_us();
    state.phase=1;state.transactions++;state.completed=state.restore_mask=0;
    owner.gate1=REG(0x3c50004cu);owner.gate4=REG(0x3c50006cu);
    owner.pins2=REG(0x3cf00040u);owner.pins3=REG(0x3cf00060u);
    owner.active=true;owner.saved=owner.configured=false;
    REG(0x3c50004cu)&=~APB_GATE;REG(0x3c50006cu)&=~SOURCE_GATE;
    REG(0x3cf00040u)=(owner.pins2&0x0fffffffu)|0x20000000u;
    REG(0x3cf00060u)=(owner.pins3&~15u)|2u;ln_arm1176_barrier();
    deadline=began+20000u;budget=1000000u;bool ok=false;
    state.error=67;if(!ready())goto cleanup;
    owner.control=IIC(0);owner.status=IIC(4);owner.address=IIC(8);
    owner.source=IIC(0x14);owner.extra=IIC(0x18);owner.saved=true;
    state.hardware_status=owner.status;
    state.error=66;if(owner.status&0x20u)goto cleanup;
    owner.configured=true;state.phase=2;state.error=67;
    IIC(8)=0x40;if(!ready())goto cleanup;
    IIC(0x14)=0;if(!ready())goto cleanup;
    IIC(0x18)=0;if(!ready())goto cleanup;
    IIC(4)=0x80;if(!ready())goto cleanup;IIC(0)=0;if(!ready())goto cleanup;
    IIC(0x20)=0x3f00;
    state.error=68;if(!start(slave,false))goto cleanup;
    state.error=69;if(!send(reg))goto cleanup;
    if(out){
        state.error=70;if(!stop()||!start(slave,true))goto cleanup;
        for(uint32_t n=0;n<bytes;n++){
            if(!ready())goto cleanup;
            uint32_t control=IIC(0);IIC(0)=n+1u<bytes?control|0x80u:control&~0x80u;
            if(!complete())goto cleanup;
            out[n]=(uint8_t)IIC(12);state.completed++;
        }
    }else for(uint32_t n=0;n<bytes;n++){
        state.error=69;if(!send(data[n]))goto cleanup;state.completed++;
    }
    ok=true;state.error=0;
cleanup:
    if(owner.saved)state.hardware_status=IIC(4);
    if(!ln_s5l8720_i2c_recover()){ok=false;state.error=72;}
    state.elapsed_us=ln_s5l8720_time_us()-began;
    if(state.elapsed_us>state.max_elapsed_us)state.max_elapsed_us=state.elapsed_us;
    if(!ok)state.failures++;
    return ok;
}
bool ln_s5l8720_i2c_read(uint8_t slave,uint8_t reg,uint8_t *out,uint32_t bytes){
    return out&&transact(slave,reg,out,0,bytes);
}
bool ln_s5l8720_i2c_write(uint8_t slave,uint8_t reg,const uint8_t *data,uint32_t bytes){
    return data&&transact(slave,reg,0,data,bytes);
}
void ln_s5l8720_i2c_snapshot(struct ln_s5l8720_i2c_status *out){if(out)*out=state;}
