#include "tc_rt.h"
#include <stdio.h>
#include <stdlib.h>

#define CAP 262144u
#define RAM 0x2000000u
#define SCRATCH 0x70000000u
static unsigned char mem[RAM + 0x4000u], dirty[RAM + 0x4000u];
static u32 touched[CAP], count, code_lo, code_hi, events;
static u64 trace[CAP];
static struct { u64 v[2]; } answers[2][CAP];
static u32 given[2], taken[2];

/* A byte the original did not read is no input: it holds a pattern, so that C reading too much or elsewhere shows. */
static unsigned char unset(u32 a) { return (unsigned char)(a*59u ^ 0xa7u); }

void tc_reset(u32 start, u32 end) {
    static int ready;
    u32 k;
    for (k = 0; !ready && k < sizeof(mem); ++k) mem[k] = unset(k);
    ready = 1;
    while (count) {
        u32 a = touched[--count];
        mem[a] = unset(a);
        dirty[a] = 0;
    }
    events = given[0] = given[1] = taken[0] = taken[1] = 0;
    code_lo = start;
    code_hi = end;
}

void tc_seed(u32 a, u32 value) {
    if (a >= SCRATCH) a = a - SCRATCH + RAM;
    if (a >= sizeof(mem)) exit(3);
    if (!dirty[a]) {
        if (count == CAP) exit(3);
        touched[count++] = a;
        dirty[a] = 1;
    }
    mem[a] = (unsigned char)value;
}

void tc_answer(int device, u64 lo, u64 hi) {
    u32 n = given[device]++;
    if (n >= CAP) exit(3);
    answers[device][n].v[0] = lo;
    answers[device][n].v[1] = hi;
}

static u64 next_answer(int device, u64 *hi) {
    u32 n = taken[device];
    *hi = 0;
    if (n >= given[device]) return 0;
    taken[device]++;
    *hi = answers[device][n].v[1];
    return answers[device][n].v[0];
}

static void log_value(u64 x) {
    if (events == CAP) exit(4);
    trace[events++] = x;
}

void tc_report(void) {
    u32 i;
    for (i = 0; i < count; ++i) {
        u32 a = touched[i];
        if (dirty[a] == 2) printf(" %x=%x",a < RAM ? a : a - RAM + SCRATCH,(unsigned)mem[a]);
    }
    printf(" |");
    for (i = 0; i < events; ++i) printf(" %llx",trace[i]);
    puts("");
}

/* A callee is not run: its target and argument registers are recorded, the registers a callee may change are
   spoilt, and the vector gives its results. */
static void spoil(u64 *low, u64 *high) {
    *low += 0x9e3779b97f4a7c15ull;
    *high += 0x9e3779b97f4a7c15ull;
}
void tc_call(Cpu *c, u32 target) {
    u64 f;
    u32 i;
    log_value(2);
    log_value(target);
    for (i = 4; i < 12; ++i) log_value(c->r[i]);
    for (i = 12; i < 20; ++i) log_value(c->f[i]);
    log_value(c->r[29]);
    for (i = 1; i < 26; ++i) if (i < 16 || i > 23) spoil(&c->r[i],&c->rh[i]);
    for (i = 1; i < 20; ++i) c->f[i] += 0x00155555u;
    for (i = 1; i < 33; ++i) spoil(&c->vf[i].d[0],&c->vf[i].d[1]);
    for (i = 1; i < 16; ++i) c->vi[i] = (c->vi[i] + 0x155u) & 0xffffu;
    spoil(&c->lo,&c->lo1);
    spoil(&c->hi,&c->hi1);
    c->sa = (c->sa + 4u) & 15u;
    c->acc += 0x00155555u;
    c->r[2] = next_answer(0,&f);
    c->f[0] = (u32)f;
}
void tc_tail(Cpu *c, u32 target) {
    tc_call(c,target);
    c->pc = (u32)c->r[31];
}
void tc_interrupts(Cpu *c, int enable) {
    c->status = enable ? c->status | 0x10000u : c->status & ~0x10000u;
    log_value(3);
    log_value(enable ? 56u : 57u);
}

/* An index into mem, or a device register's physical address (0x10000000 up). */
static u32 locate(Cpu *c, u32 a, u32 size) {
    u32 top = a >> 28, low = a & 0x1fffffffu;
    if (a & (size - 1u)) c->fault = 4;
    else if (a >> 14 == SCRATCH >> 14) return a - SCRATCH + RAM;
    else if ((top < 4 || (top >= 8 && top < 12)) && low >= 0x100000u && low < RAM) {
        if (low >= code_lo && low < code_hi) c->fault = 8;
        return low;
    } else if ((top < 2 || (top >= 8 && top < 12)) && low >= 0x10000000u && low < 0x14000000u) return low;
    else c->fault = 2;
    return 0;
}

static u64 load(u32 a, u32 size) {
    u64 v = 0;
    while (size--) v = v << 8 | mem[a + size];
    return v;
}
static void store(u32 a, u32 size, u64 v) {
    u32 i;
    for (i = 0; i < size; ++i, v >>= 8) {
        if (!dirty[a + i]) {
            if (count == CAP) exit(3);
            touched[count++] = a + i;
        }
        dirty[a + i] = 2;
        mem[a + i] = (unsigned char)v;
    }
}
static u64 device(int writing, u32 a, u32 size, u64 lo, u64 *hi) {
    if (!writing) lo = next_answer(1,hi);
    log_value(writing != 0);
    log_value(a);
    log_value(size);
    log_value(size < 8 ? lo & ((1ull << 8*size) - 1) : lo);
    log_value(*hi);
    return lo;
}

u64 rd(Cpu *c, u32 address, u32 size) {
    u32 a = locate(c,address,size);
    u64 hi = 0;
    if (c->fault) return 0;
    return a >= 0x10000000u ? device(0,a,size,0,&hi) : load(a,size);
}
void wr(Cpu *c, u32 address, u32 size, u64 value) {
    u32 a = locate(c,address,size);
    u64 hi = 0;
    if (c->fault) return;
    if (a >= 0x10000000u) (void)device(1,a,size,value,&hi);
    else store(a,size,value);
}
/* The quadword instructions ignore the low four address bits. */
Q128 rdq(Cpu *c, u32 address) {
    u32 a = locate(c,address & ~15u,16);
    Q128 q;
    q.d[0] = q.d[1] = 0;
    if (c->fault) return q;
    if (a >= 0x10000000u) q.d[0] = device(0,a,16,0,&q.d[1]);
    else { q.d[0] = load(a,8); q.d[1] = load(a + 8,8); }
    return q;
}
void wrq(Cpu *c, u32 address, Q128 value) {
    u32 a = locate(c,address & ~15u,16);
    if (c->fault) return;
    if (a >= 0x10000000u) (void)device(1,a,16,value.d[0],&value.d[1]);
    else { store(a,8,value.d[0]); store(a + 8,8,value.d[1]); }
}
