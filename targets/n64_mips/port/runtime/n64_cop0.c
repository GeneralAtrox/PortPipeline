#include "n64.h"

static void schedule(Cpu *c) {
    u32 dt=(u32)(c->cp[11]-c->cp[9]);
    m.compare=m.clock+(dt?dt:1ull<<32);
}
void tc_cp_write(Cpu *c,u32 i,u64 v) {
    if (i==13) v=(c->cp[13]&~0x300ull)|(v&0x300);
    if (i==11) c->cp[13]&=~0x8000ull;
    /* EntryHi carries the sign-extended VPN in 32-bit kernel mode. */
    c->cp[i]=i==10?sx(v):(u32)v;
    if (i==9 || i==11) schedule(c);
}
void exception(Cpu *c,u32 code,int delay) {
    c->cp[13]=(c->cp[13]&0xff00)|(code<<2)|(delay?0x80000000u:0);
    if (code==11) c->cp[13]|=1u<<28; /* Cause.CE = COP1 */
    if (!(c->cp[12]&2)) c->cp[14]=sx(c->pc-(delay?4u:0u));
    c->cp[12]|=2;
    c->pc=0x80000180;
    c->fault=0;
    c->reserved=UINT32_MAX;
}
