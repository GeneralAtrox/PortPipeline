#include "tc_rt.h"
#include <stdio.h>
#include <stdlib.h>

#define CAP 65536u
#define RAM 0x800000u
static unsigned char mem[RAM], dirty[RAM];
static u32 touched[CAP], count, lo, hi, calls, events;
static u64 trace[CAP];
static struct {u32 addr; unsigned char value;} extra[CAP];
static u32 used;

void tc_reset(u32 start, u32 end) {
    while (count) {
        u32 a = touched[--count];
        mem[a] = dirty[a] = 0;
    }
    used = events = calls = 0;
    lo = start & 0x1fffffffu;
    hi = end & 0x1fffffffu;
}

void tc_seed(u32 a, u32 value) {
    if (a >= RAM || count >= CAP) exit(3);
    if (!dirty[a]) touched[count++] = a;
    dirty[a] = 1;
    mem[a] = (unsigned char)value;
}

static void log_value(u64 x) {
    if (events == CAP) exit(4);
    trace[events++] = x;
}

void tc_report(void) {
    u32 i;
    for (i=0; i<count; ++i) {
        u32 a = touched[i];
        if (dirty[a]==2) printf(" %x=%x",a,(unsigned)mem[a]);
    }
    for (i=0; i<used; ++i) printf(" %x=%x",extra[i].addr,(unsigned)extra[i].value);
    printf(" |");
    for (i=0; i<events; ++i) printf(" %llx",trace[i]);
    puts("");
}

void tc_call(Cpu *c, u32 target) {
    u32 i;
    log_value(2);
    log_value(target);
    for (i=4; i<12; ++i) log_value(c->r[i]);
    log_value(fp_get(c,12,64));
    log_value(fp_get(c,14,64));
    c->r[2] = c->call_step + (c->call_step>>63 ? 64ull : 17ull) * calls++;
}

static u32 physical(Cpu *c, u32 addr, u32 size, int store) {
    u32 a = tc_translate(c,addr,store);
    if (addr & (size-1u))
        c->fault = store ? 5u : 4u;
    if (!store && a < hi && a+size > lo) c->fault = 8;
    return a;
}

static unsigned char *outside(u32 a, int create) {
    u32 i;
    for (i=0; i<used; ++i) if (extra[i].addr==a) return &extra[i].value;
    if (!create) return NULL;
    if (used == CAP) exit(5);
    extra[used].addr = a;
    return &extra[used++].value;
}

u64 rd(Cpu *c, u32 address, u32 size) {
    u32 a = physical(c,address,size,0), i;
    u64 v = 0;
    if (c->fault) return 0;
    for (i=0; i<size; ++i) {
        unsigned char *p = a<RAM ? &mem[a+i] : outside(a+i,0);
        v = (v<<8) | (p ? *p : 0u);
    }
    if (a>=RAM) { log_value(0); log_value(a); log_value(size); log_value(v); }
    return v;
}

void wr(Cpu *c, u32 address, u32 size, u64 value) {
    u32 a = physical(c,address,size,1), i;
    if (c->fault) return;
    if (a>=RAM) {
        log_value(1); log_value(a); log_value(size);
        log_value(value & (UINT64_MAX >> (64u-8u*size)));
    }
    for (i=size; i>0; --i) {
        u32 p = a+i-1;
        if (a<RAM) { tc_seed(p,(u32)value); dirty[p]=2; }
        else *outside(p,1) = (unsigned char)value;
        value >>= 8;
    }
    c->reserved = UINT32_MAX;
}

u64 reserve(Cpu *c, u32 addr, u32 n) {
    u64 v = rd(c,addr,n);
    c->reserved = tc_translate(c,addr,0);
    c->cp[17] = c->reserved >> 4;
    return n==4 ? sx(v) : v;
}

u64 conditional(Cpu *c, u32 addr, u32 n, u64 v) {
    int ok = physical(c,addr,n,1)==c->reserved;
    if (ok) wr(c,addr,n,v);
    c->reserved = UINT32_MAX;
    return (u64)ok;
}

void tc_tick(Cpu *c) {
    if ((++c->ticks & 1u)==0) {
        c->cp[9] = word(c->cp[9]+1);
        if (c->cp[9]==c->cp[11]) c->cp[13] |= 0x8000u;
    }
    c->cp[1] = c->cp[1]<=c->cp[6] ? 31 : c->cp[1]-1;
}

void tc_cp_write(Cpu *c, u32 index, u64 value) {
    u64 mask = UINT64_MAX;
    switch (index) {
    case 1: case 8: case 15: case 27: case 29: return;
    case 0: mask = 0x8000003fu; break;
    case 2: case 3: mask = 0x3fffffffu; break;
    case 4: mask = ~0x7fffffull; break;
    case 5: mask = 0x1ffe000u; break;
    case 6: mask = 31; c->cp[1] = 31; break;
    case 9: case 17: mask = UINT32_MAX; break;
    case 10: mask = 0xc00000ffffffe0ffull; break;
    case 11: mask = UINT32_MAX; c->cp[13] &= ~0x8000ull; break;
    case 12: mask = 0xff57ffffu; break;
    case 13: mask = 0x300u; break;
    case 16: mask = 0x0f00800fu; break;
    case 19: mask = 15; break;
    case 20: mask = ~0x1ffffffffull; break;
    case 26: mask = 0xff; break;
    case 28: mask = 0x0fffffc0u; break;
    }
    c->cp[index] = (c->cp[index] & ~mask) | (value & mask);
}
