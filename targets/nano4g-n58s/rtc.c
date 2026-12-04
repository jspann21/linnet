/* Linnet D1759 read-only calendar owner. Observed hardware format, confirmed
 * by Apple's disk-image register setter: 0x50..0x55 are binary seconds,
 * minutes, hours, day, month, year (2000); seconds includes control bit 6.
 * Registers 0x56 onward belong to a separate alarm and are left untouched.
 * The reference BCD/weekday layout did not match hardware and is rejected.
 * Two identical complete reads inside 60 ms exclude a torn second rollover;
 * invalid dates/seconds control and stale observations never become UI time. */
#include "rtc.h"
#include "hal/s5l8720/i2c.h"
static struct ln_calendar calendar;
static uint8_t first[6],last[6];
static uint32_t phase,due,began,sampled,reads,accepted,rejected,failures,error;
static bool valid;
bool ln_n58_rtc_decode(const uint8_t raw[6],struct ln_calendar *out){
    if(!raw||!out)return false;
    if((raw[0]&0xc0u)!=0x40u)return false;
    uint8_t second=raw[0]&0x3fu,minute=raw[1],hour=raw[2],day=raw[3],month=raw[4],year=raw[5];
    static const uint8_t days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(second>59u||minute>59u||hour>23u||!month||month>12u||!day||year>99u||
       day>days[month-1u]+(month==2u&&!(year&3u)))return false;
    /* The chip calendar has no weekday field. Derive Sunday=0 from date. */
    uint32_t elapsed=0;
    for(unsigned y=0;y<year;y++)elapsed+=365u+!(y&3u);
    for(unsigned m=1;m<month;m++)elapsed+=days[m-1u]+(m==2u&&!(year&3u));
    elapsed+=day-1u;
    *out=(struct ln_calendar){.year=(uint16_t)(2000u+year),.month=month,.day=day,
        .hour=hour,.minute=minute,.second=second,.weekday=(uint8_t)((elapsed+6u)%7u)};
    return true;
}
void ln_n58_rtc_init(uint32_t now){
    calendar=(struct ln_calendar){0};
    for(unsigned n=0;n<6;n++)first[n]=last[n]=0;
    phase=began=sampled=reads=accepted=rejected=failures=error=0;due=now;valid=false;
}
void ln_n58_rtc_invalidate(uint32_t now){phase=0;valid=false;due=now;}
uint32_t ln_n58_rtc_deadline(void){return due;}
bool ln_n58_rtc_poll(uint32_t now){
    if((int32_t)(now-due)<0)return false;
    if(phase&&now-began>=60000u){phase=0;rejected++;error=2;}
    uint8_t *destination=phase?last:first;
    if(!ln_s5l8720_i2c_read(0x73,0x50,destination,6)){
        phase=0;due=now+1000000u;failures++;error=1;valid=false;return false;
    }
    reads++;
    if(!phase){began=now;phase=1;due=now+1000u;return false;}
    phase=0;due=now+1000000u;
    bool same=true;for(unsigned n=0;n<6;n++)if(first[n]!=last[n])same=false;
    struct ln_calendar next;
    if(!same||!ln_n58_rtc_decode(last,&next)){
        rejected++;error=same?4u:3u;valid=false;return false;
    }
    bool changed=!valid||calendar.second!=next.second||calendar.minute!=next.minute||
        calendar.hour!=next.hour||calendar.day!=next.day||calendar.month!=next.month||calendar.year!=next.year;
    calendar=next;sampled=now;accepted++;error=0;valid=true;return changed;
}
enum ln_calendar_read_result ln_n58_rtc_snapshot(uint32_t now,struct ln_calendar *out){
    if(!out)return LN_CALENDAR_READ_UNAVAILABLE;
    if(!valid||now-sampled>=2000000u)return accepted||rejected?LN_CALENDAR_READ_INVALID:LN_CALENDAR_READ_UNAVAILABLE;
    *out=calendar;return LN_CALENDAR_READ_VALID;
}
void ln_n58_rtc_diagnostics(uint32_t out[14]){
    if(!out)return;
    uint32_t a=0,b=0;for(unsigned n=0;n<4;n++)a|=(uint32_t)last[n]<<(8u*n);
    for(unsigned n=4;n<6;n++)b|=(uint32_t)last[n]<<(8u*(n-4u));
    const uint32_t values[]={phase,error,reads,accepted,rejected,failures,sampled,due,valid,a,b,
        calendar.year,calendar.month|((uint32_t)calendar.day<<8),
        calendar.second|((uint32_t)calendar.minute<<8)|((uint32_t)calendar.hour<<16)|((uint32_t)calendar.weekday<<24)};
    for(unsigned n=0;n<14;n++)out[n]=values[n];
}
