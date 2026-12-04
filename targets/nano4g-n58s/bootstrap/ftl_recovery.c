/* Original allocation reconciliation. The historical context and independent
 * data replay must agree on one owner per usable superblock before a future
 * writer can even plan recovery. No NAND I/O or context publication occurs. */
#include "ftl_recovery.h"
static unsigned u16(const uint8_t *p){return (unsigned)p[0]|((unsigned)p[1]<<8);}
static uint32_t u32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void fail(struct ln_n58_ftl_recovery *s,unsigned error){if(!s->error)s->error=error;s->phase=5;}
void ln_n58_ftl_recovery_begin(struct ln_n58_ftl_recovery *s,
    const struct ln_n58_ftl_control *c,const uint16_t historical[8192],unsigned logs){
    if(!s)return;
    *s=(struct ln_n58_ftl_recovery){.phase=1,.control=c,.historical=historical};
    if(!c||!historical||logs>18||!c->context||(c->phase!=2&&c->phase!=3)||!c->ownership_ready||
       c->usable<=23||c->usable>8192||c->free_count>20||c->free_head>=20||
       (c->pages!=256&&c->pages!=512)||
       c->references_checked!=ln_n58_ftl_control_reference_count(c)){
        fail(s,1);return;
    }
    s->usable=c->usable;s->logical=c->usable-23;s->pages=c->pages;s->expected_logs=logs;
    s->historical_phase=c->phase;s->historical_maximum=s->maximum=u32(c->context+4);
    for(unsigned n=0;n<3;n++){
        unsigned block=c->controls[n];
        if(block>=s->usable||s->owner[block]){fail(s,2);return;}
        s->owner[block]=1;
    }
}
void ln_n58_ftl_recovery_base(struct ln_n58_ftl_recovery *s,unsigned logical,
                              unsigned closed,uint32_t sequence){
    if(!s||s->phase==5)return;
    if(s->phase!=1||logical!=s->next_base||logical>=s->logical){fail(s,3);return;}
    unsigned historical=s->historical[logical],selected=closed==0xffffu?historical:closed;
    if(selected>=s->usable||historical>=s->usable||s->owner[selected]){fail(s,4);return;}
    if(closed==0xffffu)s->missing_bases++;
    else{
        if(sequence>s->historical_maximum&&sequence-s->historical_maximum>=0x80000000u){fail(s,5);return;}
        /* A closed replacement absent from the committed map must postdate
         * that commit's known data sequence. Older stale tails cannot take
         * ownership from a historical reservation. Wrap remains unsupported. */
        if(closed!=historical){
            if(sequence<=s->historical_maximum||sequence-s->historical_maximum>=0x80000000u){fail(s,5);return;}
            s->moved_bases++;
        }
        if(sequence>s->maximum)s->maximum=sequence;
    }
    s->map[logical]=(uint16_t)selected;s->owner[selected]=2;
    if(++s->next_base==s->logical)s->phase=2;
}
void ln_n58_ftl_recovery_log(struct ln_n58_ftl_recovery *s,unsigned index,
    unsigned logical,unsigned block,unsigned current,uint32_t sequence){
    if(!s||s->phase==5)return;
    if(s->phase!=2||index!=s->scanned_logs||index>=s->expected_logs||logical>=s->logical||
       block>=s->usable||current>s->pages){fail(s,6);return;}
    for(unsigned n=0;n<index;n++)if(s->log_blocks[n]==block){fail(s,6);return;}
    s->log_blocks[index]=(uint16_t)block;
    s->scanned_logs++;
    if(!current){s->stale_logs++;return;}
    if(s->owner[block]){fail(s,7);return;}
    bool historical=false;
    for(unsigned n=0;n<17;n++){
        const uint8_t *record=s->control->context+0x1a4u+20u*n;
        if(u16(record+4)==block&&u16(record+6)==logical)historical=true;
    }
    if((!historical&&sequence<=s->historical_maximum)||
       (sequence>s->historical_maximum&&sequence-s->historical_maximum>=0x80000000u)){
        fail(s,8);return;
    }
    s->owner[block]=3;s->live_logs++;
    if(sequence>s->maximum)s->maximum=sequence;
}
void ln_n58_ftl_recovery_finish(struct ln_n58_ftl_recovery *s){
    if(!s||s->phase==5)return;
    if(s->phase!=2||s->next_base!=s->logical||s->scanned_logs!=s->expected_logs||s->live_logs>17){fail(s,9);return;}
    for(unsigned block=0;block<s->usable;block++)if(!s->owner[block]){
        if(s->free_count>=20){fail(s,10);return;}
        s->free[s->free_count++]=(uint16_t)block;
        bool before=false;
        for(unsigned n=0;n<s->control->free_count;n++){
            unsigned slot=(s->control->free_head+n)%20;
            if(u16(s->control->context+14+2*slot)==block)before=true;
        }
        if(!before)s->changed_free++;
    }
    if(s->free_count+s->live_logs!=20u){fail(s,11);return;}
    s->phase=4;
    /* A complete disjoint replay is still not permission to erase unused
     * blocks. Recovery publication, full copy/readback, bad-block handling
     * and an admitted writable lifecycle must precede allocation. */
}
void ln_n58_ftl_recovery_status(const struct ln_n58_ftl_recovery *s,uint32_t out[16]){
    if(!s||!out)return;
    const uint32_t v[]={s->phase,s->error,s->next_base,s->logical,s->scanned_logs,s->live_logs,
        s->moved_bases,s->missing_bases,s->stale_logs,s->free_count,s->changed_free,s->maximum,
        s->historical_maximum,s->historical_phase,s->expected_logs,0};
    for(unsigned n=0;n<16;n++)out[n]=v[n];
}
