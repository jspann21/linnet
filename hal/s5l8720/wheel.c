/* Owned N58 clickwheel controller. Aperture/packet facts are pinned to
 * Rockbox commit 01e6db8f5aebb605917f027594386fe1a6379029, s5l87xx.h and
 * firmware/target/arm/ipod/button-clickwheel.c; no implementation is copied.
 * N58 pin facts come from Apple Disk Mode body 0x2e39c: GPIO10.7/11.0..2
 * select function 2. The shared reference's GPIO14 profile did not handshake.
 * Passive native observation confirmed the stopped aperture and gate33.
 * This driver deliberately separates raw transport from target input policy. */
#include "wheel.h"
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define W(o) REG(0x3c200000u+(o))
#define GATE REG(0x3c50004cu)
#define PINS10 REG(0x3cf00140u)
#define PINS11 REG(0x3cf00160u)
#define PIN10_MASK 0xf0000000u
#define PIN11_MASK 0x00000fffu
#define GATE_MASK 2u
static struct ln_s5l8720_wheel_status state;
static struct {uint32_t gate,pins10,pins11,control,command,timing,mode;} before;
static uint32_t handshake_deadline;
static bool fail(uint32_t error){
    state.phase=LN_S5L8720_WHEEL_FAILED;state.error=error;
    state.buttons=0;state.touched=0;return false;
}
bool ln_s5l8720_wheel_active(void){return state.owned;}
bool ln_s5l8720_wheel_close(void){
    if(!state.owned)return true;
    uint32_t flags=ln_arm1176_irq_save();
    GATE&=~GATE_MASK;ln_arm1176_barrier();
    W(0)=0;W(4)=0;W(0x10)=0;W(0x14)=7;ln_arm1176_barrier();
    uint32_t started=ln_s5l8720_time_us();bool stopped=false;
    for(unsigned budget=0;budget<20000u;budget++){
        if(!(W(0x14)&7u)){stopped=true;break;}
        if(ln_s5l8720_time_us()-started>=1000u)break;
    }
    W(8)=before.timing;W(0x10)=before.mode;
    W(4)=before.command;W(0)=before.control;ln_arm1176_barrier();
    bool ok=stopped&&W(0)==before.control&&W(4)==before.command&&
        W(8)==before.timing&&W(0x10)==before.mode&&!(W(0x14)&7u);
    if(ok){
        PINS10=(PINS10&~PIN10_MASK)|(before.pins10&PIN10_MASK);
        PINS11=(PINS11&~PIN11_MASK)|(before.pins11&PIN11_MASK);ln_arm1176_barrier();
        ok=((PINS10^before.pins10)&PIN10_MASK)==0&&((PINS11^before.pins11)&PIN11_MASK)==0;
    }
    if(ok){
        GATE=(GATE&~GATE_MASK)|(before.gate&GATE_MASK);ln_arm1176_barrier();
        ok=((GATE^before.gate)&GATE_MASK)==0;
    }
    if(ok){state.owned=0;state.phase=LN_S5L8720_WHEEL_OFF;
        state.error=0;state.buttons=0;state.touched=0;}
    else (void)fail(73);
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_wheel_init(void){
    if(state.owned)return false;
    state=(struct ln_s5l8720_wheel_status){.error=64};
    if(!ln_arm1176_runtime_ready()||!ln_s5l8720_time_init())return false;
    uint32_t flags=ln_arm1176_irq_save();
    before.gate=GATE;before.pins10=PINS10;before.pins11=PINS11;
    /* Refuse another owner's clock or interrupt lease before any write. */
    if(!(before.gate&GATE_MASK)||(REG(0x38e00010u)&(1u<<23))||
       (REG(0x38e00018u)&(1u<<23))){
        ln_arm1176_irq_restore(flags);return fail(65);
    }
    GATE&=~GATE_MASK;ln_arm1176_barrier();
    before.control=W(0);before.command=W(4);before.timing=W(8);before.mode=W(0x10);
    if(before.control||before.command||before.mode||(W(0x14)&7u)){
        GATE=(GATE&~GATE_MASK)|(before.gate&GATE_MASK);ln_arm1176_barrier();
        ln_arm1176_irq_restore(flags);return fail(66);
    }
    state.owned=1;
    PINS10=(PINS10&~PIN10_MASK)|0x20000000u;
    PINS11=(PINS11&~PIN11_MASK)|0x00000222u;
    W(0)=0;W(0x10)=1;W(8)=0x20000;W(0x14)=7;
    W(0)=0x380000;ln_arm1176_barrier();
    W(0x1c)=0x8000023a;W(4)=before.command|1u;ln_arm1176_barrier();
    bool ok=(PINS10&PIN10_MASK)==0x20000000u&&(PINS11&PIN11_MASK)==0x222u&&
        W(0)==0x380000&&W(8)==0x20000&&W(0x10)==1;
    state.phase=LN_S5L8720_WHEEL_WAIT;state.error=0;
    handshake_deadline=ln_s5l8720_time_us()+100000u;
    if(!ok){(void)ln_s5l8720_wheel_close();(void)fail(67);}
    ln_arm1176_irq_restore(flags);return ok;
}
bool ln_s5l8720_wheel_poll(void){
    if(!state.owned||state.phase==LN_S5L8720_WHEEL_FAILED)return false;
    if(GATE&GATE_MASK)return fail(68);
    uint32_t now=ln_s5l8720_time_us();
    uint32_t events=W(0x14)&7u;
    if(events){
        state.last_events=events;state.last_status=W(0xc);
        /* Apple Disk Mode body 0x2e414 checks status0c bit0 before RX.
         * Transmit completion alone does not supply an input packet. */
        bool received=(state.last_status&1u)!=0;
        uint32_t raw=received?W(0x18):0;
        W(0x14)=events;ln_arm1176_barrier();
        if(!received)goto deadline;
        state.last_packet=raw;
        if((raw&0x8000ffffu)==0x8000023au){
            state.handshakes++;state.phase=LN_S5L8720_WHEEL_READY;
            state.buttons=(raw>>16)&31u;state.touched=0;
            state.timestamp_us=now;return true;
        }
        unsigned position=(raw>>16)&127u;
        if((raw&0x800000ffu)==0x8000001au&&(!(raw&(1u<<30))||position<96u)){
            state.packets++;state.buttons=(raw>>8)&31u;
            state.touched=(raw>>30)&1u;state.position=(uint8_t)position;
            state.timestamp_us=now;
            if(state.phase==LN_S5L8720_WHEEL_READY)return true;
        }else{
            state.invalid_packets++;state.buttons=0;state.touched=0;
        }
    }
deadline:
    if(state.phase==LN_S5L8720_WHEEL_WAIT&&(int32_t)(now-handshake_deadline)>=0)return fail(69);
    return false;
}
void ln_s5l8720_wheel_snapshot(struct ln_s5l8720_wheel_status *out){if(out)*out=state;}
