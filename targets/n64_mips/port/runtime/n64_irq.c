#include "n64.h"

void advance(u32 ticks) {
    Cpu *c=&m.cpu;
    if (!ticks) {
        u64 deadline=m.next_vi;
        if (m.compare<deadline) deadline=m.compare;
        if (m.ai_due && m.ai_due<deadline) deadline=m.ai_due;
        if (m.sp_due>m.clock && m.sp_due<deadline) deadline=m.sp_due;
        ticks=(u32)(deadline-m.clock);
    }
    m.clock+=ticks;
    c->cp[9]=(u32)(c->cp[9]+ticks);
    if (m.clock>=m.compare) {
        c->cp[13]|=0x8000;
        m.compare+=1ull<<32;
    }
    if (m.ai_due && m.clock>=m.ai_due) {
        m.mi[2]|=AI;
        m.ai_due=m.ai_next;
        m.ai_next=0;
    }
    /* Complete the RSP once the guest has taken a pending DP interrupt. */
    if (m.sp_due && m.clock>=m.sp_due && !(m.mi[2]&m.mi[3]&DP)) sp_complete();
    if (m.clock>=m.next_vi) {
        m.next_vi+=vi_period();
        m.vi++;
        m.mi[2]|=VI;
        n64_vi();
    }
}
void irq_poll(Cpu *c) {
    if (m.mi[2]&m.mi[3]) c->cp[13]|=0x400;
    else c->cp[13]&=~0x400ull;
    if ((c->cp[12]&7)==1 && (c->cp[12]&c->cp[13]&0xff00))
        exception(c,0,0);
}
