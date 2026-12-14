#include "tc_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u64 get(void) {
    u64 v;
    if (scanf_s("%llx",&v)!=1) exit(2);
    return v;
}

int main(void) {
    unsigned id;
    while (scanf_s("%x",&id)==1) {
        Cpu c;
        u32 i, n, end;
        if (id>=program_count) return 1;
        memset(&c,0,sizeof(c));
        c.pc = (u32)get();
        end = (u32)get();
        tc_reset(c.pc,end);
        c.budget = 4096;
        c.reserved = UINT32_MAX;
        c.cp[1] = 31;
        c.cp[12] = get();
        c.cp[15] = 0xb22;
        c.fcsr = (u32)get();
        c.call_step = get();
        for (i=1; i<32; ++i) c.r[i] = get();
        for (i=0; i<32; ++i) c.f[i] = get();
        n = (u32)get();
        for (i=0; i<n; ++i) {
            u32 a = (u32)get();
            tc_seed(a,(u32)get());
        }
        programs[id](&c);
        printf("%x %x %llx %llx %x %llx",c.fault,c.pc,c.hi,c.lo,c.fcsr,c.cp[12]);
        for (i=0; i<32; ++i) printf(" %llx",c.r[i]);
        for (i=0; i<32; ++i) printf(" %llx",c.f[i]);
        for (i=0; i<32; ++i) if (i!=1 && i!=9) printf(" %llx",c.cp[i]);
        tc_report();
    }
    return ferror(stdin) ? 2 : 0;
}
