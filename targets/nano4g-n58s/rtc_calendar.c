/* D1759 calendar writes use binary registers 0x50..0x55, with bit 6 set in
 * the seconds byte. After the I2C quiet period, the advancing counter confirms
 * the calendar write. Pending hardware state survives errors and init. */
#include "rtc_calendar.h"
#include "rtc.h"
#include "hal/s5l8720/i2c.h"
#include "hal/s5l8720/timer.h"

#define QUIET_US 1100000u
#define PAIR_US 60000u
#define SAMPLE_US 250000u
#define BATCH_US 150000u
#define GUARD_US 2100000u
#define GUARD_MIN_US 1000000u
#define GUARD_POLL_US 100000u
#define TOTAL_US 10000000u
#define BACKUP_MAX_US 8000000u
/* Do not begin another setting too late to finish the longest bounded
 * guard, two samples and progress quiet period within TOTAL_US. */
#define RESTORE_RESERVE_US 4000000u

enum {
 IDLE=0,BACKUP_C0,BACKUP_FIRST,BACKUP_SECOND,BACKUP_C1,
 SET_QUIET,SET_COUNTER,WRITE,SET_POST,SET_GUARD,
 VERIFY_C0,VERIFY_FIRST,VERIFY_SECOND,VERIFY_C1,
 RESTORE_QUIET,RESTORE_COUNTER,RESTORE_WRITE,RESTORE_POST,RESTORE_GUARD,
 RESTORE_C0,RESTORE_FIRST,RESTORE_SECOND,RESTORE_C1,
 OBSERVE_C0,OBSERVE_FIRST,OBSERVE_SECOND,OBSERVE_C1,
 PROGRESS_QUIET,PROGRESS_C0,PROGRESS_FIRST,PROGRESS_SECOND,PROGRESS_C1
};
enum { E_BUS=1,E_DECODE,E_PAIR,E_MISMATCH,E_DEADLINE,E_CLOSE,
       E_COUNTER,E_GUARD,E_OWNER,E_AGE,E_PROGRESS,E_BUDGET };
enum { GOAL_NONE=0,GOAL_REQUESTED,GOAL_BASELINE };
static struct {
 bool initialized,pending,post_valid,unsafe,quiescent,issued_io;
 uint32_t post_counter,post_at,last_write_at,last_mask,last_bus_error;
} owner;
static struct {
 uint32_t phase,error,operations,writes,started,backup_at,due,deadline,rollback,verify_at,index;
 enum ln_calendar_result result;
 uint8_t requested[6],desired[6],backup[6],first[6],restore[6];
 uint8_t verify_first[6],verify_second[6],restored_first[6],restored_second[6];
 uint8_t observed[6],progress_base[6],progress_final[6];
 uint32_t rollback_phase,rollback_error,rollback_at,verify_first_at,verify_second_at;
 uint32_t total_deadline,pair_at,sample_counter,sample_base,sample_tries;
 uint32_t backup_counter,last_counter,set_counter,restore_counter;
 uint32_t set_post_counter,set_post_at,set_guard_counter,set_guard_at;
 uint32_t restore_post_counter,restore_post_at,restore_guard_counter,restore_guard_at;
 uint32_t observed_counter,observed_at,progress_counter,progress_at,progress_goal;
 uint32_t set_ack_mask,restore_ack_mask;
 bool attempted,backup_valid,lineage,observed_valid,requested_observed,baseline_observed,progress_valid;
} save;

static bool same(const uint8_t *a,const uint8_t *b){for(unsigned n=0;n<6;n++)if(a[n]!=b[n])return false;return true;}
static void copy6(uint8_t *out,const uint8_t *in){for(unsigned n=0;n<6;n++)out[n]=in[n];}
static bool encode(const struct ln_calendar *c,uint8_t raw[6]){
 if(!c||c->year<2000u||c->year>2099u||c->second>=60u)return false;
 raw[0]=c->second|0x40u;raw[1]=c->minute;raw[2]=c->hour;
 raw[3]=c->day;raw[4]=c->month;raw[5]=(uint8_t)(c->year-2000u);
 struct ln_calendar checked;return ln_n58_rtc_decode(raw,&checked);
}
static bool advance(const uint8_t raw[6],uint32_t seconds,uint8_t out[6]){
 struct ln_calendar c;if(seconds>32u||!ln_n58_rtc_decode(raw,&c))return false;
 static const uint8_t days[]={31,28,31,30,31,30,31,31,30,31,30,31};
 while(seconds--){
  if(++c.second<60u)continue;c.second=0;
  if(++c.minute<60u)continue;c.minute=0;
  if(++c.hour<24u)continue;c.hour=0;
  if(++c.day<=days[c.month-1u]+(c.month==2u&&!(c.year&3u)))continue;c.day=1;
  if(++c.month<=12u)continue;c.month=1;
  if(++c.year>2099u)return false;
 }
 return encode(&c,out);
}
static uint32_t packed(const uint8_t *p){return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16);}
static uint32_t count32(const uint8_t *p){return packed(p)|((uint32_t)p[3]<<24);}
static bool expired(uint32_t now,uint32_t deadline){return (int32_t)(now-deadline)>=0;}
static void remember(uint32_t error,uint32_t now){
 if(!save.error)save.error=error;
 /* Retain the first failed setting/progress observation across restoration. */
 if(save.attempted&&!save.rollback_error){
  save.rollback_phase=save.phase;save.rollback_error=error;save.rollback_at=now;
 }
}
bool ln_n58_rtc_calendar_busy(void){return save.phase!=IDLE;}
bool ln_n58_rtc_calendar_blocks_reads(void){
 return save.phase!=IDLE||owner.pending||owner.unsafe||(owner.initialized&&!owner.quiescent);
}
uint32_t ln_n58_rtc_calendar_deadline(void){
 if(!save.phase)return UINT32_MAX;
 uint32_t due=save.due;
 if((int32_t)(save.deadline-due)<0)due=save.deadline;
 if((int32_t)(save.total_deadline-due)<0)due=save.total_deadline;
 return due;
}
static enum ln_calendar_result done(enum ln_calendar_result result,uint32_t now){
 save.phase=IDLE;save.result=result;save.due=now;
 /* This invalidates the cache only. blocks_reads prevents new0x50 reads
  * until pending/unsafe state has actually been resolved. */
 ln_n58_rtc_invalidate(now);return result;
}
void ln_n58_rtc_calendar_init(void){
 if(owner.initialized)return;
 owner.initialized=true;owner.quiescent=true;
 save.result=LN_CALENDAR_UNAVAILABLE;
}
static void phase(uint32_t next,uint32_t now,uint32_t wait,uint32_t allowance){
 save.phase=next;save.due=now+wait;save.deadline=now+allowance;
}
static void sample_begin(uint32_t base,uint32_t now){
 save.sample_base=base;save.sample_tries=0;save.pair_at=0;
 phase(base,now,0,SAMPLE_US);
}
static void sample_restart(uint32_t now){
 save.phase=save.sample_base;save.pair_at=0;save.due=now+10000u;
}
static void unknown_observe(uint32_t now){
 save.progress_goal=GOAL_NONE;save.observed_valid=false;
 if(owner.pending||owner.unsafe){(void)done(LN_CALENDAR_UNKNOWN,now);return;}
 sample_begin(OBSERVE_C0,now);
}
static bool lineage(uint32_t counter,uint32_t now,uint32_t cap){
 save.last_counter=counter;
 uint32_t delta=counter-save.backup_counter,age=now-save.backup_at;
 uint32_t elapsed=age/1000000u;
 if(!save.backup_valid||age>TOTAL_US||delta>cap||delta>elapsed+1u||elapsed>delta+1u){
  save.lineage=false;remember(E_COUNTER,now);return false;
 }
 return save.lineage;
}
static bool matches_anchor(const uint8_t *raw,const uint8_t *anchor,uint32_t counter){
 uint32_t delta=counter-save.backup_counter;if(!save.lineage||delta>10u)return false;
 uint8_t value[6];uint32_t low=delta?delta-1u:0u;
 for(uint32_t n=low;n<=delta+1u;n++)if(advance(anchor,n,value)&&same(value,raw))return true;
 return false;
}
static bool controller_closed(void){
 struct ln_s5l8720_i2c_status bus;ln_s5l8720_i2c_snapshot(&bus);
 return !ln_s5l8720_i2c_active()&&bus.phase==0u&&bus.error!=66u&&
  (!owner.issued_io||owner.last_mask==31u)&&!owner.unsafe;
}
static void progress_begin(uint32_t goal,uint32_t now){
 save.progress_goal=goal;copy6(save.progress_base,save.observed);
 save.progress_counter=save.observed_counter;save.progress_at=save.observed_at;
 phase(PROGRESS_QUIET,now,QUIET_US,QUIET_US+SAMPLE_US);
}
static void restore_begin(uint32_t error,uint32_t now){
 remember(error,now);
 if(owner.pending||owner.unsafe){(void)done(LN_CALENDAR_UNKNOWN,now);return;}
 if(save.rollback){unknown_observe(now);return;}
 save.rollback=1;
 if(!save.lineage||!save.backup_valid||now-save.backup_at>BACKUP_MAX_US){
  remember(E_AGE,now);unknown_observe(now);return;
 }
 phase(RESTORE_QUIET,now,QUIET_US,QUIET_US+SAMPLE_US);
}
static void pending_post(bool restoration,uint32_t now){
 /* Fresh post-attempt baseline follows the last attempted data byte.
  * A failed byte is included even if its application is ambiguous. */
 phase(restoration?RESTORE_POST:SET_POST,now,0,BATCH_US);
}
static void fail(uint32_t error,uint32_t now){
 uint32_t failed_phase=save.phase;remember(error,now);
 if(!save.attempted){(void)done(LN_CALENDAR_UNAVAILABLE,now);return;}
 if(owner.unsafe){(void)done(LN_CALENDAR_UNKNOWN,now);return;}
 if(failed_phase==WRITE||failed_phase==RESTORE_WRITE){
  pending_post(failed_phase==RESTORE_WRITE,now);return;
 }
 /* Do not invent a baseline after a failed post-counter read, and never
  * turn a guard timeout into permission to write a rollback. */
 if(owner.pending){(void)done(LN_CALENDAR_UNKNOWN,now);return;}
 if(save.rollback){
  if(failed_phase>=OBSERVE_C0){(void)done(LN_CALENDAR_UNKNOWN,now);return;}
  unknown_observe(now);return;
 }
 restore_begin(error,now);
}
static bool io(uint8_t reg,uint8_t *raw,uint32_t bytes,bool write,uint32_t now,uint32_t *ended){
 if(write){
  save.attempted=true;save.writes++;owner.pending=true;owner.post_valid=false;
  owner.quiescent=false;owner.last_write_at=now;
 }
 owner.issued_io=true;
 bool ok=write?ln_s5l8720_i2c_write(0x73u,reg,raw,bytes):ln_s5l8720_i2c_read(0x73u,reg,raw,bytes);
 *ended=ln_s5l8720_time_us();save.operations++;
 if(write)owner.last_write_at=*ended;
 struct ln_s5l8720_i2c_status bus;ln_s5l8720_i2c_snapshot(&bus);
 owner.last_mask=bus.restore_mask;owner.last_bus_error=bus.error;
 if(ln_s5l8720_i2c_active()||bus.phase||bus.restore_mask!=31u||bus.error==66u){
  owner.unsafe=true;owner.quiescent=false;remember(E_OWNER,*ended);return false;
 }
 if(!ok||bus.completed!=bytes){remember(E_BUS,*ended);return false;}
 return true;
}
static bool sample_phase(uint32_t p){
 return (p>=BACKUP_C0&&p<=BACKUP_C1)||(p>=VERIFY_C0&&p<=VERIFY_C1)||
  (p>=RESTORE_C0&&p<=RESTORE_C1)||(p>=OBSERVE_C0&&p<=OBSERVE_C1)||
  (p>=PROGRESS_C0&&p<=PROGRESS_C1);
}
static void sample_failed(uint32_t error,uint32_t now){
 if(++save.sample_tries<3u&&!expired(now,save.deadline))sample_restart(now);
 else fail(error,now);
}
static void sample_complete(uint32_t base,const uint8_t *raw,uint32_t counter,uint32_t now){
 copy6(save.observed,raw);save.observed_counter=counter;save.observed_at=now;save.observed_valid=true;
 if(base==BACKUP_C0){
  copy6(save.backup,raw);save.backup_counter=counter;save.backup_at=now;
  save.backup_valid=save.lineage=true;save.last_counter=counter;
  phase(SET_QUIET,now,QUIET_US,QUIET_US+SAMPLE_US);return;
 }
 (void)lineage(counter,now,10u);
 if(base==VERIFY_C0){
  save.requested_observed=matches_anchor(raw,save.requested,counter);
  if(save.requested_observed&&save.set_ack_mask==63u&&!save.error){
   progress_begin(GOAL_REQUESTED,now);return;
  }
  restore_begin(save.error?save.error:E_MISMATCH,now);return;
 }
 if(base==RESTORE_C0){
  save.baseline_observed=matches_anchor(raw,save.backup,counter);
  if(!save.baseline_observed)remember(E_MISMATCH,now);
  progress_begin(GOAL_BASELINE,now);return;
 }
 if(base==OBSERVE_C0){progress_begin(GOAL_NONE,now);return;}
 /* Progress is separate from desired/baseline identity. A settled clock
  * can be safely handed off with UNKNOWN without falsifying restoration. */
 copy6(save.progress_final,raw);
 uint32_t elapsed=now-save.progress_at,seconds=elapsed/1000000u;
 uint32_t low=seconds?seconds-1u:1u;if(!low)low=1u;
 bool moves=false;uint8_t value[6];
 for(uint32_t n=low;n<=seconds+1u&&n<=3u;n++)
  if(advance(save.progress_base,n,value)&&same(value,raw))moves=true;
 save.progress_valid=moves&&elapsed>=QUIET_US&&elapsed<2500000u&&counter!=save.progress_counter;
 owner.quiescent=save.progress_valid&&!owner.pending&&!owner.unsafe&&controller_closed();
 if(!save.progress_valid)remember(E_PROGRESS,now);
 if(save.progress_goal==GOAL_REQUESTED){
  if(owner.quiescent&&matches_anchor(raw,save.requested,counter)&&save.set_ack_mask==63u&&!save.error){
   (void)done(LN_CALENDAR_SAVED,now);return;
  }
  restore_begin(save.error?save.error:E_MISMATCH,now);return;
 }
 bool baseline=save.progress_goal==GOAL_BASELINE&&save.baseline_observed&&
  owner.quiescent&&matches_anchor(raw,save.backup,counter);
 (void)done(baseline?LN_CALENDAR_RESTORED:LN_CALENDAR_UNKNOWN,now);
}
enum ln_calendar_result ln_n58_rtc_calendar_begin(const struct ln_calendar *value,uint32_t now){
 uint8_t requested[6];if(!encode(value,requested))return LN_CALENDAR_INVALID;
 ln_n58_rtc_calendar_init();
 /* Never clear an outstanding hardware guard merely to accept another Save.
  * A value-only UNKNOWN may retry once its quiescence was independently proved. */
 if(ln_n58_rtc_calendar_blocks_reads()||!controller_closed())return LN_CALENDAR_UNAVAILABLE;
 save=(__typeof__(save)){.result=LN_CALENDAR_PENDING,.started=now,.total_deadline=now+TOTAL_US};
 copy6(save.requested,requested);copy6(save.desired,requested);
 sample_begin(BACKUP_C0,now);ln_n58_rtc_invalidate(now);return LN_CALENDAR_PENDING;
}
enum ln_calendar_result ln_n58_rtc_calendar_step(uint32_t now){
 if(!save.phase)return save.result;
 /* Total expiry is terminal. Pending/quiescence latches remain intact. */
 if(expired(now,save.total_deadline)){
  remember(E_BUDGET,now);return done(save.attempted?LN_CALENDAR_UNKNOWN:LN_CALENDAR_UNAVAILABLE,now);
 }
 if(expired(now,save.deadline)){
  fail(save.phase==SET_GUARD||save.phase==RESTORE_GUARD?E_GUARD:E_DEADLINE,now);return save.phase?LN_CALENDAR_PENDING:save.result;
 }
 if(!expired(now,save.due)||ln_s5l8720_i2c_active())return LN_CALENDAR_PENDING;
 uint32_t p=save.phase;
 if(p==SET_QUIET||p==RESTORE_QUIET){
  phase(p==SET_QUIET?SET_COUNTER:RESTORE_COUNTER,now,0,BATCH_US);return LN_CALENDAR_PENDING;
 }
 if(p==PROGRESS_QUIET){sample_begin(PROGRESS_C0,now);return LN_CALENDAR_PENDING;}
 if(sample_phase(p)&&p!=save.sample_base&&now-save.pair_at>=PAIR_US){
  sample_failed(E_PAIR,now);return save.phase?LN_CALENDAR_PENDING:save.result;
 }
 bool write=p==WRITE||p==RESTORE_WRITE;
 bool calendar=sample_phase(p)&&(p-save.sample_base==1u||p-save.sample_base==2u);
 uint8_t raw[6]={0};uint32_t bytes=calendar?6u:4u;uint8_t reg=calendar?0x50u:0x5cu;
 if(write){
  reg=(uint8_t)(0x50u+save.index);bytes=1;
  raw[0]=(p==WRITE?save.desired:save.restore)[save.index];
 }
 if(sample_phase(p)&&p==save.sample_base)save.pair_at=now;
 uint32_t ended;
 bool ok=io(reg,raw,bytes,write,now,&ended);save.due=ended;
 if(ok&&p==VERIFY_FIRST){copy6(save.verify_first,raw);save.verify_first_at=ended;}
 if(ok&&p==VERIFY_SECOND){copy6(save.verify_second,raw);save.verify_second_at=ended;}
 if(ok&&p==RESTORE_FIRST)copy6(save.restored_first,raw);
 if(ok&&p==RESTORE_SECOND)copy6(save.restored_second,raw);
 if(expired(ended,save.total_deadline)){
  remember(E_BUDGET,ended);return done(save.attempted?LN_CALENDAR_UNKNOWN:LN_CALENDAR_UNAVAILABLE,ended);
 }
 if(!ok){fail(owner.unsafe?E_OWNER:E_BUS,ended);return save.phase?LN_CALENDAR_PENDING:save.result;}
 if(expired(ended,save.deadline)){
  fail(p==SET_GUARD||p==RESTORE_GUARD?E_GUARD:E_DEADLINE,ended);return save.phase?LN_CALENDAR_PENDING:save.result;
 }
 if(write){
  if(p==WRITE)save.set_ack_mask|=1u<<save.index;else save.restore_ack_mask|=1u<<save.index;
  if(++save.index==6u)pending_post(p==RESTORE_WRITE,ended);
  return LN_CALENDAR_PENDING;
 }
 if(sample_phase(p)){
  uint32_t base=save.sample_base,sub=p-base;
  if(ended-save.pair_at>=PAIR_US){sample_failed(E_PAIR,ended);return save.phase?LN_CALENDAR_PENDING:save.result;}
  if(sub==0u)save.sample_counter=count32(raw);
  else if(sub==1u){copy6(save.first,raw);save.verify_at=ended;save.due=ended+1000u;}
  else if(sub==2u){
   struct ln_calendar decoded;
   if(!same(save.first,raw)||!ln_n58_rtc_decode(raw,&decoded)){
    sample_failed(!same(save.first,raw)?E_PAIR:E_DECODE,ended);return save.phase?LN_CALENDAR_PENDING:save.result;
   }
   copy6(save.observed,raw);
  }else{
   uint32_t c=count32(raw);
   if(c!=save.sample_counter){sample_failed(E_PAIR,ended);return save.phase?LN_CALENDAR_PENDING:save.result;}
   sample_complete(base,save.observed,c,ended);return save.phase?LN_CALENDAR_PENDING:save.result;
  }
  save.phase++;return LN_CALENDAR_PENDING;
 }
 uint32_t c=count32(raw);save.last_counter=c;
 if(p==SET_COUNTER){
  if(!lineage(c,ended,3u)||c==save.backup_counter||!advance(save.requested,c-save.backup_counter,save.desired)){
   fail(E_COUNTER,ended);return save.result;
  }
  save.set_counter=c;save.index=0;phase(WRITE,ended,0,BATCH_US);return LN_CALENDAR_PENDING;
 }
 if(p==RESTORE_COUNTER){
  uint32_t age=ended-save.backup_at,total_age=ended-save.started;
  if(!lineage(c,ended,8u)||age>BACKUP_MAX_US||total_age>TOTAL_US-RESTORE_RESERVE_US||
     !advance(save.backup,c-save.backup_counter,save.restore)){
   remember(E_AGE,ended);unknown_observe(ended);return LN_CALENDAR_PENDING;
  }
  save.restore_counter=c;save.index=0;phase(RESTORE_WRITE,ended,0,BATCH_US);return LN_CALENDAR_PENDING;
 }
 if(p==SET_POST||p==RESTORE_POST){
  owner.post_counter=c;owner.post_at=ended;owner.post_valid=true;
  if(p==SET_POST){save.set_post_counter=c;save.set_post_at=ended;}
  else{save.restore_post_counter=c;save.restore_post_at=ended;}
  phase(p==SET_POST?SET_GUARD:RESTORE_GUARD,ended,GUARD_POLL_US,GUARD_US);return LN_CALENDAR_PENDING;
 }
 if(p==SET_GUARD||p==RESTORE_GUARD){
  if(owner.post_valid&&ended-owner.post_at>=GUARD_MIN_US&&c!=owner.post_counter){
   owner.pending=false;(void)lineage(c,ended,10u);
   if(p==SET_GUARD){save.set_guard_counter=c;save.set_guard_at=ended;}
   else{save.restore_guard_counter=c;save.restore_guard_at=ended;}
   if(p==SET_GUARD&&save.error){restore_begin(save.error,ended);return save.phase?LN_CALENDAR_PENDING:save.result;}
   sample_begin(p==SET_GUARD?VERIFY_C0:RESTORE_C0,ended);return LN_CALENDAR_PENDING;
  }
  save.due=ended+GUARD_POLL_US;return LN_CALENDAR_PENDING;
 }
 fail(E_OWNER,ended);return save.phase?LN_CALENDAR_PENDING:save.result;
}
bool ln_n58_rtc_calendar_close(void){
 ln_n58_rtc_calendar_init();
 if(save.phase&&!save.attempted){remember(E_CLOSE,ln_s5l8720_time_us());(void)done(LN_CALENDAR_UNAVAILABLE,ln_s5l8720_time_us());}
 uint32_t began=ln_s5l8720_time_us();
 for(unsigned n=0;save.phase&&n<12000u;n++){
  uint32_t current=ln_s5l8720_time_us();
  if(current-began>=12000000u)break;
  (void)ln_n58_rtc_calendar_step(current);
  if(!save.phase)break;
  uint32_t due=ln_n58_rtc_calendar_deadline(),after=ln_s5l8720_time_us();
  if((int32_t)(due-after)>0){
   uint32_t wait=due-after;if(wait>1000u)wait=1000u;
   if(!ln_s5l8720_delay_us(wait))break;
  }
 }
 if(save.phase){remember(E_CLOSE,ln_s5l8720_time_us());return false;}
 /* Result UNKNOWN is historical calendar-value uncertainty. It is not a
  * reason to destroy a separately established safe controller/clock handoff. */
 return !owner.pending&&!owner.unsafe&&owner.quiescent&&controller_closed();
}
void ln_n58_rtc_calendar_diagnostics(uint32_t out[14]){
 if(!out)return;
 const uint32_t v[]={save.phase,save.error,save.operations,save.writes,save.result,save.attempted,
  save.started,save.due,save.deadline,save.rollback,save.backup_at,save.verify_at,
  packed(save.desired),packed(save.desired+3)};
 for(unsigned n=0;n<14;n++)out[n]=v[n];
}
void ln_n58_rtc_calendar_detail(uint32_t out[14]){
 if(!out)return;
 const uint32_t v[]={save.rollback_phase,save.rollback_error,save.rollback_at,save.verify_first_at,
  save.verify_second_at,save.rollback,packed(save.desired),packed(save.desired+3),
  packed(save.backup),packed(save.backup+3),packed(save.verify_first),packed(save.verify_first+3),
  packed(save.verify_second),packed(save.verify_second+3)};
 for(unsigned n=0;n<14;n++)out[n]=v[n];
}
void ln_n58_rtc_calendar_protocol(uint32_t out[14]){
 if(!out)return;
 uint32_t flags=owner.pending|((uint32_t)owner.unsafe<<1)|((uint32_t)owner.quiescent<<2)|
  ((uint32_t)owner.post_valid<<3)|((uint32_t)save.backup_valid<<4)|((uint32_t)save.lineage<<5)|
  ((uint32_t)save.requested_observed<<6)|((uint32_t)save.baseline_observed<<7)|
  ((uint32_t)save.progress_valid<<8)|((uint32_t)ln_n58_rtc_calendar_blocks_reads()<<9)|
  ((save.set_ack_mask==63u)<<10)|((save.restore_ack_mask==63u)<<11)|
  ((uint32_t)save.attempted<<12)|((owner.last_mask==31u)<<13)|
  ((save.result==LN_CALENDAR_RESTORED)<<14)|((save.result==LN_CALENDAR_SAVED)<<15);
 const uint32_t v[]={1,flags,save.backup_counter,save.set_counter,save.set_post_counter,save.set_post_at,
  save.set_guard_counter,save.set_guard_at,save.restore_counter,save.restore_post_counter,
  save.restore_post_at,save.restore_guard_counter,save.restore_guard_at,save.last_counter};
 for(unsigned n=0;n<14;n++)out[n]=v[n];
}
void ln_n58_rtc_calendar_timing(uint32_t out[14]){ln_n58_rtc_calendar_protocol(out);}
void ln_n58_rtc_calendar_observation(uint32_t out[14]){
 if(!out)return;
 const uint32_t v[]={packed(save.restore),packed(save.restore+3),
  packed(save.restored_first),packed(save.restored_first+3),packed(save.restored_second),packed(save.restored_second+3),
  packed(save.progress_base),packed(save.progress_base+3),packed(save.progress_final),packed(save.progress_final+3),
  save.progress_counter,save.observed_counter,save.progress_at,save.observed_at};
 for(unsigned n=0;n<14;n++)out[n]=v[n];
}
