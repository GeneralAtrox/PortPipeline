#include "tc_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The vectors are one long line of hexadecimal numbers each; reading them by hand is most of the speed. */
static int letter(void) {
    static char text[1 << 16];
    static size_t at, have;
    if (at == have) {
        have = fread(text,1,sizeof(text),stdin);
        at = 0;
        if (!have) return EOF;
    }
    return text[at++];
}
static int next(u64 *v) {
    int ch = letter(), any = 0;
    *v = 0;
    while (ch == ' ' || ch == '\n' || ch == '\r') ch = letter();
    for (; ch != EOF; ch = letter(), any = 1) {
        int digit = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
        if (digit < 0) break;
        *v = *v << 4 | (u64)digit;
    }
    return any;
}
static u64 get(void) {
    u64 v;
    if (!next(&v)) exit(2);
    return v;
}
static u32 get32(void) { return (u32)get(); }

int main(void) {
    static char buffer[1 << 16];
    u64 id;
    setvbuf(stdout,buffer,_IOFBF,sizeof(buffer));
    while (next(&id)) {
        Cpu c;
        u32 i, n, end;
        if (id >= program_count) return 1;
        memset(&c,0,sizeof(c));
        c.pc = get32();
        end = get32();
        tc_reset(c.pc,end);
        c.budget = 400000;
        for (i = 1; i < 32; ++i) { c.r[i] = get(); c.rh[i] = get(); }
        c.lo = get(); c.lo1 = get(); c.hi = get(); c.hi1 = get();
        c.sa = get32();
        for (i = 0; i < 32; ++i) c.f[i] = get32();
        c.acc = get32();
        c.fcsr = get32();
        c.status = get32();
        for (i = 1; i < 33; ++i) { c.vf[i].d[0] = get(); c.vf[i].d[1] = get(); }
        c.vf[0].w[3] = 0x3f800000u;
        for (i = 1; i < 16; ++i) c.vi[i] = get32();
        c.q = get32(); c.vfi = get32(); c.rnd = get32();
        c.vstatus = get32(); c.mac = get32(); c.clip = get32();
        for (i = 0; i < 2; ++i) for (n = get32(); n; --n) {
            u64 lo = get();
            tc_answer((int)i,lo,get());
        }
        for (n = get32(); n; --n) {
            u32 a = get32();
            tc_seed(a,get32());
        }
        programs[id](&c);
        printf("%x %x",c.fault,c.pc);
        for (i = 0; i < 32; ++i) printf(" %llx %llx",c.r[i],c.rh[i]);
        printf(" %llx %llx %llx %llx %x",c.lo,c.lo1,c.hi,c.hi1,c.sa);
        for (i = 0; i < 32; ++i) printf(" %x",c.f[i]);
        printf(" %x %x %x",c.acc,c.fcsr,c.status);
        for (i = 0; i < 33; ++i) printf(" %llx %llx",c.vf[i].d[0],c.vf[i].d[1]);
        for (i = 0; i < 16; ++i) printf(" %x",c.vi[i]);
        printf(" %x %x %x %x %x %x",c.q,c.vfi,c.rnd,c.vstatus,c.mac,c.clip);
        tc_report();
    }
    return ferror(stdin) ? 2 : 0;
}
