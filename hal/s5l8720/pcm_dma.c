/* Native ARM1176 PL080 audio owner. Peripheral/request/IRQ locations use the
 * pinned N58 hardware reference documented in audio.md. No NAND FMI DMA or
 * Classic clock gate is shared. Register semantics: ARM DDI0196 PL080. */
#include "pcm_dma.h"
#include "memory_layout.h"
#include "timer.h"
#include "hal/arm1176/state.h"
#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define DMA(o) REG(0x38200000u+(o))
#define I2S(o) REG(0x3ca00000u+(o))
#define GATE REG(0x3c500048u)
#define GATE_BIT (1u<<11)
static bool acquired,owned,unsafe;
static uint32_t original_gate,original_configuration;
static uint32_t serial_snapshot[14];
void ln_n58_pcm_serial_diagnostics(uint32_t out[14]){
    for(unsigned n=0;n<14;n++)out[n]=serial_snapshot[n];
}
static uint32_t transfer_snapshot[14];
static void capture_transfer(unsigned phase){
    const uint32_t values[]={phase,DMA(0x1c),DMA(0x14),DMA(0x18),DMA(0x110),
        DMA(0x100),DMA(0x104),DMA(0x10c),I2S(0),I2S(4),I2S(8),I2S(0x3c),I2S(0x40),REG(0x3c50000cu)};
    for(unsigned n=0;n<14;n++)transfer_snapshot[n]=values[n];
}
void ln_n58_pcm_transfer_diagnostics(uint32_t out[14]){
    for(unsigned n=0;n<14;n++)out[n]=transfer_snapshot[n];
}
static uint32_t diagnostic[14];
void ln_n58_pcm_diagnostics(uint32_t out[14]){
    for(unsigned n=0;n<14;n++)out[n]=diagnostic[n];
    out[12]=(acquired?1u:0u)|(owned?2u:0u)|(unsafe?4u:0u);
}
static uint32_t identity(unsigned offset){
    uint32_t value=0;
    for(unsigned n=0;n<4;n++)value|=(DMA(offset+4*n)&255u)<<(8*n);
    return value;
}
static bool acquire(void){
    if(unsafe||!ln_arm1176_runtime_ready()){diagnostic[0]=1;return false;}
    if(acquired)return true;
    diagnostic[1]++;diagnostic[8]=GATE;
    original_gate=GATE&GATE_BIT;GATE&=~GATE_BIT;ln_arm1176_barrier();diagnostic[9]=GATE;
    /* Take no inherited DMA channel, pending interrupt, endian policy or
     * firmware transfer. The native boot path must have quiesced it. */
    diagnostic[2]=identity(0xfe0);diagnostic[3]=identity(0xff0);
    diagnostic[4]=DMA(0x1c);diagnostic[5]=DMA(0x14);diagnostic[6]=DMA(0x18);diagnostic[7]=DMA(0x30);
    /* ARM DDI0196G,3.4.16: PL080's documented configuration byte is0x0a
     * (eight channels, dual32-bit AHB,16 requestors). Ignore only revision;
     * do not confuse the configuration byte with reserved zero bits. */
    uint32_t reason=(diagnostic[2]&0xff0fffffu)!=0x0a041080u?2u:
        diagnostic[3]!=0xb105f00du?3u:diagnostic[4]?4u:diagnostic[5]?5u:diagnostic[6]?6u:
        (diagnostic[7]&6u)?7u:0;
    diagnostic[0]=reason;
    if(reason){
        GATE=(GATE&~GATE_BIT)|original_gate;ln_arm1176_barrier();
        diagnostic[13]=(GATE&GATE_BIT)==original_gate;return false;
    }
    original_configuration=DMA(0x30);acquired=true;return true;
}
bool ln_n58_pcm_idle(void){
    return !unsafe&&(!acquired||(!(DMA(0x1c)&1u)&&!(DMA(0x110)&(1u<<17))));
}
bool ln_n58_pcm_stop(void){
    if(unsafe)return false;
    if(!acquired)return true;
    if(!owned)return !(DMA(0x1c)&1u);
    DMA(0x110)|=1u<<18;ln_arm1176_barrier();
    uint32_t began=ln_s5l8720_time_us();
    unsigned budget=1000000;
    while(DMA(0x110)&(1u<<17)){
        if(!budget--||ln_s5l8720_time_us()-began>=20000u){
            /* The caller must retain all audio buffers after uncertain DMA. */
            capture_transfer(2);unsafe=true;return false;
        }
    }
    DMA(0x110)=0;I2S(8)=0;ln_arm1176_barrier();
    if(DMA(0x1c)&1u){unsafe=true;return false;}
    DMA(8)=1;DMA(0x10)=1;owned=false;return true;
}
static bool begin(const int16_t *samples,uint32_t frames,bool continuing){
    uintptr_t address=(uintptr_t)samples;
    diagnostic[10]=(uint32_t)address;diagnostic[11]=frames;
    if(!samples||(address&3u)||!frames||frames>2047u||
       address<LN_N58_AUDIO_START||address>=LN_N58_AUDIO_START+LN_N58_AUDIO_BYTES||
       frames*4u>LN_N58_AUDIO_START+LN_N58_AUDIO_BYTES-address){diagnostic[0]=8;return false;}
    if(!acquire())return false;
    if(continuing){
        if(!owned||(DMA(0x1c)&1u)||(DMA(0x110)&(1u<<17))||
           !(DMA(0x14)&1u)||(DMA(0x18)&1u))return false;
    }else if(!ln_n58_pcm_stop())return false;
    DMA(0x110)=0;DMA(8)=1;DMA(0x10)=1;
    DMA(0x30)=original_configuration|1u;
    DMA(0x100)=(uint32_t)address;DMA(0x104)=0x3ca00010u;DMA(0x108)=0;
    DMA(0x10c)=frames*2u|(2u<<12)|(1u<<15)|(1u<<18)|(1u<<21)|
        (1u<<26)|(1u<<28)|(1u<<31);
    ln_arm1176_barrier();owned=true;
    I2S(8)=6;DMA(0x110)=1u|(10u<<6)|(1u<<11);ln_arm1176_barrier();capture_transfer(1);return true;
}
bool ln_n58_pcm_begin(const int16_t *p,uint32_t n){return begin(p,n,false);}
bool ln_n58_pcm_rearm(const int16_t *p,uint32_t n){return begin(p,n,true);}
bool ln_n58_pcm_serial_probe(void){
    for(unsigned n=0;n<14;n++)serial_snapshot[n]=0;
    if(owned||!acquire())return false;
    /* No channel is armed and no host/source buffer is submitted. The caller
     * owns freshly initialized I2S and keeps every analog output muted.
     * Compare raw status; no undocumented FIFO-empty bit is assumed. This
     * observation is not DMA, clock-frequency or audible-output admission. */
    serial_snapshot[0]=1;serial_snapshot[1]=I2S(0x3c);
    serial_snapshot[6]=I2S(0);serial_snapshot[7]=I2S(4);
    serial_snapshot[8]=I2S(8);serial_snapshot[9]=I2S(0x40);
    if(!(I2S(0)&1u)||I2S(8))return false;
    /* Native TXCOM0 disables the transmitter. Enable it before the CPU
     * writes, just as the DMA owner does before its peripheral writes. */
    I2S(8)=6;ln_arm1176_barrier();
    I2S(0x10)=0;I2S(0x10)=0;ln_arm1176_barrier();
    serial_snapshot[2]=I2S(0x3c);
    bool filled=serial_snapshot[2]!=serial_snapshot[1],empty=false;
    if(filled){
        uint32_t began=ln_s5l8720_time_us();unsigned budget=1000000;
        do{
            serial_snapshot[3]=I2S(0x3c);
            if(serial_snapshot[3]==serial_snapshot[1]){empty=true;break;}
            serial_snapshot[5]=ln_s5l8720_time_us()-began;
            if(!budget--||serial_snapshot[5]>=20000u)break;
        }while(true);
        serial_snapshot[5]=ln_s5l8720_time_us()-began;
    }
    I2S(8)=0;ln_arm1176_barrier();serial_snapshot[4]=I2S(0x3c);
    serial_snapshot[10]=DMA(0x1c);serial_snapshot[11]=DMA(0x14);serial_snapshot[12]=DMA(0x18);
    bool idle=!serial_snapshot[10]&&!serial_snapshot[11]&&!serial_snapshot[12];
    serial_snapshot[0]=filled&&empty&&idle?2u:3u;
    return serial_snapshot[0]==2u;
}
void ln_n58_pcm_interrupt(bool enabled){
    if(owned&&!unsafe)DMA(0x110)=(DMA(0x110)&~(3u<<14))|(enabled?3u<<14:0);
}
void ln_n58_pcm_status(uint32_t out[5]){
    for(unsigned n=0;n<5;n++)out[n]=0;
    if(!acquired||unsafe){out[1]=1;return;}
    out[0]=DMA(0x14)&1u;out[1]=DMA(0x18)&1u;
    out[2]=DMA(0x10c)&0xfffu;out[3]=DMA(0x110);out[4]=I2S(0x3c);
}
bool ln_n58_pcm_release(void){
    if(!ln_n58_pcm_stop())return false;
    if(!acquired)return true;
    if(DMA(0x1c))return false;
    DMA(0x30)=original_configuration;ln_arm1176_barrier();
    GATE=(GATE&~GATE_BIT)|original_gate;acquired=false;return true;
}
