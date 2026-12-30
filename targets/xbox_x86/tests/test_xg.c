/* Differential harness for xg_proof.py. No console startup, user input or files. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "xbp_direct_call.h"
#include "xbp_xg.h"

typedef void (*Fn)(XbCpu *);
typedef struct Case { const char *name; u32 addr; const XbpXg *cfg; Fn native, tx; } Case;
#include "fixture.h"

#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
enum { SP = 0x12080, A = 0x12100, B = 0x12140, DEST = 0x12180, START = SP-128, N = 512, RUNS = 160000 };
static u8 ram[0x600000];
u8 *xbp_mem = ram, *xbp_vm;
u32 xbp_vm_frame[16384], xbp_vm_alias[1<<20], xbp_depth, xbp_call_slow_mask, xbp_hook_count;
u16 xbp_direct_span[1<<20];
u64 xbp_ticks, *xbp_nm_fcw_hits;
u32 xbp_nm_fcw_last = ~0u;
static XbpNmStat *stat_now;
static u32 mode = NXR_NATIVE, diffs, planting;

static struct Events { u32 count, slow, pc[8], depth[8]; } events;
u32 xbp_ticks_room(void) { return 16384 - (u32)(xbp_ticks & 16383u); }
void xbp_ticks_add(u32 n) { xbp_ticks += n; }
u64 xbp_ticks_get(void) { return xbp_ticks; }
void xbp_ticks_set(u64 n) { xbp_ticks = n; }
void xbp_tick_slow(XbCpu *c, u32 sp) { (void)c; events.slow = sp; }
void xbp_nm_fcw(u32 v) { (void)v; }
void xbp_nm_diff(XbpNmStat *s, u32 k, u32 a, u32 b)
{
    (void)s;
    if (!planting) fprintf(stderr, "check %x: %x vs %x\n",k,a,b);
    ++diffs;
}
void xbp_nx_time(XbpNxStat *s, u32 p, u64 t) { (void)s; (void)p; (void)t; }
u32 xbp_nm_slow(XbpNmStat *s, u64 *t, int fallback)
{
    (void)t; (void)fallback;
    stat_now = s;
    return mode;
}
void xb_x87_stop(XbCpu *c, const char *why) { (void)c; fprintf(stderr,"%s\n",why); exit(2); }
void wr16(u32 a,u32 v) { memcpy(ram+(a&0x07ffffff),&v,2); }
u32 rd16(u32 a) { u16 v; memcpy(&v,ram+(a&0x07ffffff),2); return v; }
u32 rd32(u32 a) { u32 v; memcpy(&v,ram+(a&0x07ffffff),4); return v; }
void wr32(u32 a,u32 v) { memcpy(ram+(a&0x07ffffff),&v,4); }
const XbpFn *xbp_find_fn(u32 a)
{
    for (u32 i = 0; i < COUNT(xbp_fn_table); ++i) if (xbp_fn_table[i].addr == a) return xbp_fn_table+i;
    return NULL;
}
int xbp_call_enter(XbCpu *c, u32 i, u32 t)
{
    (void)c;
    if (i >= COUNT(xbp_fn_table) || xbp_fn_table[i].addr != t) exit(6);
    u32 k = events.count++ & 7;
    events.pc[k] = t, events.depth[k] = xbp_depth++;
    return 0;
}
void xbp_call_leave(const XbCpu *c, u32 a, int tr) { (void)c; (void)a; (void)tr; --xbp_depth; }
void xb_call(XbCpu *c, u32 a)
{
    const XbpFn *f = xbp_find_fn(a);
    if (!f) exit(3);
    int tr = xbp_call_enter(c,(u32)(f-xbp_fn_table),a);
    f->fn(c);
    xbp_call_leave(c,a,tr);
}

static u32 seed = 0x530db685;
static u32 bits(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static u32 word(u32 n, u32 j)
{
    static const u32 edges[] = {
        0,0x80000000,1,0x80000001,0x007fffff,0x807fffff,0x00800000,0x80800000,0x7f7fffff,0xff7fffff,
        0x7f800000,0xff800000,0x7fc01234,0xffc02222,0x7f800001,0xff800002,0x3f800000,0xbf800000,
        0x3727c5ab,0x3727c5ac,0x3727c5ad,0xb727c5ac,0xb727c5ad,0x2edbe6fe,0x2edbe6ff,0x2edbe6fd
    };
    if (n < COUNT(edges)*33)
        return n/COUNT(edges) == j || n < COUNT(edges) ? edges[n%COUNT(edges)] : (j%16%5 ? 0 : 0x3f800000);
    u32 v = bits();
    return n%11 == 0 ? v : (v & 0x807fffff) | ((115 + bits()%25)<<23);
}

static XbCpu setup(const Case *k,u32 n)
{
    XbCpu c = {0};
    c.esp = SP+(bits()&15);
    c.eax = bits(), c.ebx = bits(), c.ecx = bits(), c.edx = bits();
    c.esi = bits(), c.edi = bits(), c.ebp = bits();
    c.af = bits()&1, c.cf = bits()&1, c.sf = bits()&1, c.zf = bits()&1, c.of = bits()&1, c.pf = bits()&1;
    c.ftop = bits()&7, c.fempty = 255, c.mxcsr = 0x1f80, c.fsw = bits()&0x473f;
    c.fcw = n%17 ? (n&1 ? 0x7f : 0x27f) : (0x7f | (bits()%4)<<10 | (n&1 ? 0x300 : 0x200));
    for (u32 i = 0; i < 8; ++i) {
        c.st[i].sig = bits(), c.st[i].se = bits()&65535;
        for (u32 j = 0; j < 4; ++j) c.xmm[i][j] = bits();
    }
    memset(ram+START, (int)(bits()&255), N);
    for (u32 i = 0; i < 32; ++i) wr32(A+i*4,word(n,i));
    u32 out[] = {DEST,A,B,A+4,A-4,B+1,DEST+3};
    u32 dst = out[bits()%COUNT(out)], kind = k->cfg->kind;
    if (kind == XG_NORMALIZE && n%8 == 1) {
        wr32(A,0x3f800000); wr32(A+4,0); wr32(A+8,0);
    }
    if (kind == XG_COORD && n%4 == 3) {
        wr32(B+12,0); wr32(B+28,0); wr32(B+44,0); wr32(B+60,0x3f800000);
    }
    wr32(c.esp+4,dst);
    wr32(c.esp+8,A);
    wr32(c.esp+12,n%13 ? B : A);
    if (kind == XG_CTOR) c.ecx = dst;
    if (kind >= XG_ROTX && kind <= XG_ROTZ) {
        u32 angle = rd32(A);
        /* A finite angle outside FSINCOS range produces just one
         * value. The translated second pop would stop the process. */
        if ((angle & 0x7fffffff) >= 0x5f000000 && (angle & 0x7fffffff) < 0x7f800000)
            angle = 0x5effffff;
        wr32(c.esp+8,angle);
    }
    if (kind == XG_INVERSE) {
        u32 det[] = {0, DEST+72, dst+8, B+20};
        wr32(c.esp+8,det[n%4]);
    }
    if (kind == XG_EPSILON) {
        wr32(c.esp+4,rd32(A));
        wr32(c.esp+8,n%5 ? (n%3 ? rd32(A+4) : 0x3f800000) : 0);
    }
    /* Vary the KSEG bits to exercise both disjoint operands and the same
     * physical bytes addressed through different views. */
    u32 view = n / 19;
    if (view & 1) c.esp |= XBP_KSEG;
    if (kind == XG_CTOR) {
        if (view & 2) c.ecx |= XBP_KSEG;
    } else if (kind != XG_EPSILON) {
        if (view & 2) wr32(c.esp+4,rd32(c.esp+4) | XBP_KSEG);
        if ((view & 4) && kind < XG_ROTX && rd32(c.esp+8))
            wr32(c.esp+8,rd32(c.esp+8) | XBP_KSEG);
        if ((view & 8) && (kind == XG_INVERSE || kind == XG_COORD || kind == XG_MULTIPLY))
            wr32(c.esp+12,rd32(c.esp+12) | XBP_KSEG);
    }
    return c;
}

typedef struct Result { XbCpu c; u8 mem[N]; u64 ticks; struct Events log; } Result;

static void run(Result *r, Fn fn, XbCpu c, u64 t)
{
    xbp_ticks = t;
    memset(&events,0,sizeof events);
    fn(&c);
    if (xbp_depth) exit(4);
    r->c = c;
    /* XbF80 ends with four bytes of ABI padding. */
    for (u32 j = 0; j < 8; ++j) {
        u8 *slot = (u8*)&r->c.st[j];
        memset(slot+12,0,sizeof(XbF80)-12);
    }
    memcpy(r->mem,ram+START,N);
    r->ticks = xbp_ticks;
    r->log = events;
}

static int same(const Result *a,const Result *b)
{
    return !memcmp(&a->c,&b->c,sizeof a->c) && !memcmp(a->mem,b->mem,N) &&
           !memcmp(&a->log,&b->log,sizeof a->log) && a->ticks == b->ticks;
}

static int verify(Case *k)
{
    u8 before[N];
    Result a = {0}, b = {0};
    for (u32 n = 0; n < RUNS; ++n) {
        XbCpu c = setup(k,n);
        u64 t = n%101 == 0 ? 16383 : n;
        memcpy(before,ram+START,N);
        xbp_hook_count = n%137 == 1;
        xbp_call_slow_mask = n%149 == 2;
        run(&a,k->tx,c,t);
        memcpy(ram+START,before,N);
        mode = n%73 ? NXR_NATIVE : NXR_CHECK;
        run(&b,k->native,c,t);
        if (!same(&a,&b) || diffs) {
            printf("%s %x n=%u sp=%x fcw=%x fsw=%x out=%x\n",k->name,k->addr,n,c.esp,c.fcw,c.fsw,rd32(c.esp+4));
            for (size_t i = 0; i < sizeof a; ++i)
                if (((u8*)&a)[i] != ((u8*)&b)[i])
                    printf("byte %zu tx=%02x got=%02x\n",i,((u8*)&a)[i],((u8*)&b)[i]);
            return 0;
        }
    }
    xbp_hook_count = xbp_call_slow_mask = 0;
    printf("%s %x %u native %llu checked %llu\n",k->name,k->addr,RUNS,stat_now->s.native,stat_now->s.checked);
    return stat_now->s.native >= 100000;
}

#ifdef HAVE_CONVERSIONS
static int conversion(Fn native, Fn tx)
{
    const double edge[] = {
        0, -0.0, 0.5, -0.5, 1.5, -1.5, -0.49999999999999994, -0.5000000000000001,
        0x1p-140, 0x1p-126, 0x1.0000000000001p-126, 0x1.000001p-1,
        0x1.ffffffp-1, 0x1.000001p28, -0x1.fffffffffffffp29, 0x1p30, -0x1p31, 0x1p63
    };
    u8 before[N];
    Result a = {0}, b = {0};
    for (u32 n = 0; n < RUNS; ++n) {
        XbCpu c = setup(cases,n);
        double d = n < COUNT(edge) ? edge[n] : (s32)bits() / 137.0;
        if (n >= COUNT(edge) && n%3 == 1) d = (float)d;
        if (n >= COUNT(edge) && n%3 == 2) d = ldexp(d, (int)(bits()%153) - 146);
        c.st[c.ftop] = nx_to80(d);
        c.fempty ^= 1u << c.ftop;
        memcpy(before,ram+START,N);
        run(&a,tx,c,n);
        memcpy(ram+START,before,N);
        mode = n%73 ? NXR_NATIVE : NXR_CHECK;
        run(&b,native,c,n);
        if (!same(&a,&b) || diffs) {
            fprintf(stderr,"__ftol2 case %u input %.17g fcw %x fsw %x/%x\n",n,d,c.fcw,a.c.fsw,b.c.fsw);
            return 0;
        }
    }
    printf("__ftol2 %u native %llu checked %llu\n",RUNS,stat_now->s.native,stat_now->s.checked);
    return stat_now->s.native >= 100000;
}
#endif

#ifdef HAVE_EXITS
static int math_exit(Fn native, Fn tx)
{
    Result a = {0}, b = {0};
    for (u32 n = 0; n < RUNS; ++n) {
        XbCpu c = setup(cases,n);
        u32 saved = n%13 ? 0x27fu : 0x7fu;
        if (saved != 0x27fu) c.fsw &= ~XF_PE; /* avoid calling the external error handler */
        wr32(c.esp,(bits() & 0xffff0000u) | saved);
        run(&a,tx,c,n);
        mode = n%73 ? NXR_NATIVE : NXR_CHECK;
        run(&b,native,c,n);
        if (!same(&a,&b) || diffs) return 0;
    }
    printf("__math_exit %u native %llu checked %llu\n",RUNS,stat_now->s.native,stat_now->s.checked);
    return stat_now->s.native >= 100000;
}
#endif

/* Corrupt a successful candidate, then require the production check path
 * to catch every field independently, including the optional determinant. */
static const XbpXg *target;
static int planted(XbCpu *c)
{
    u32 sp = c->esp, dst = c->ecx;
    if (!xbp_xg_run(c,target,0)) return 0;
    c->eax ^= 1;
    c->xmm[2][1] ^= 1;
    c->st[3].sig ^= 1;
    xbp_ticks++;
    if (target->kind == XG_CTOR) ram[dst & 0x07ffffff] ^= 1;
    else if (target->kind != XG_EPSILON) ram[rd32(sp+4) & 0x07ffffff] ^= 1;
    if (target->kind == XG_INVERSE) ram[rd32(sp+8) & 0x07ffffff] ^= 1;
    return 1;
}

static int plants(const Case *k)
{
    static void (*const writers[])(const XbCpu *, XbpMathSpan *) = {
        xbp_xg_inverse_writes, xbp_xg_multiply_writes, xbp_xg_epsilon_writes,
        xbp_xg_normalize_writes, xbp_xg_coord_writes, xbp_xg_transpose_writes,
        xbp_xg_ctor_writes, xbp_xg_rotx_writes, xbp_xg_roty_writes, xbp_xg_rotz_writes
    };
    target = k->cfg;
    XbpMathRoutine r = {NULL, writers[target->kind], planted};
    XbpNmStat stat = {0};
    XbCpu c = setup(k,1202);
    wr32(c.esp+4, target->kind == XG_EPSILON ? 0x3f800000 : DEST);
    wr32(c.esp+8, target->kind == XG_EPSILON ? 0x3f800001 : A);
    wr32(c.esp+12,B);
    if (k->cfg->kind == XG_CTOR) c.ecx = DEST;
    if (k->cfg->kind >= XG_ROTX) wr32(c.esp+8,0x3f400000);
    xbp_ticks = 0;
    planting = 1;
    xbp_math_check(&stat,&c,&r,k->tx);
    planting = 0;
    u32 count = diffs;
    diffs = 0;
    printf("%s planted %u detected\n",k->name,count);
    return count == 4u + (target->kind != XG_EPSILON) + (target->kind == XG_INVERSE);
}

static double elapsed(Fn fn, XbCpu c, u32 arg)
{
    LARGE_INTEGER start, end, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    for (u32 i = 0; i < 20000; ++i) {
        XbCpu work = c;
        wr32(c.esp+8,arg);
        wr32(c.esp+12,B);
        fn(&work);
    }
    QueryPerformanceCounter(&end);
    return (double)(end.QuadPart-start.QuadPart)*50000.0/(double)freq.QuadPart;
}

static void bench(Case *k)
{
    mode = NXR_NATIVE;
    XbCpu c = setup(k,1202);
    c.fcw = 0x7f;
    c.esp &= ~XBP_KSEG;
    u32 arg = k->cfg->kind == XG_EPSILON ? 0x3f800000 : A;
    if (k->cfg->kind >= XG_ROTX) arg = 0x3f400000;
    wr32(c.esp+4,k->cfg->kind == XG_EPSILON ? 0x3f800001 : DEST);
    wr32(c.esp+8,arg);
    wr32(c.esp+12,B);
    if (k->cfg->kind == XG_CTOR) c.ecx = DEST;
    xbp_ticks = 0;
    XbCpu probe = c;
    if (!xbp_xg_run(&probe,k->cfg,0)) { fprintf(stderr,"benchmark refused\n"); exit(5); }
    printf("%s %x tx/native ns",k->name,k->addr);
    for (int j = 0; j < 13; ++j) {
        double a, b;
        if (j&1) { a = elapsed(k->tx,c,arg); b = elapsed(k->native,c,arg); }
        else { b = elapsed(k->native,c,arg); a = elapsed(k->tx,c,arg); }
        if (j) printf(" %.2f/%.2f",a,b);
    }
    puts("");
}

int main(int argc, char **argv)
{
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);
    for (u32 i = 16; i < sizeof ram/4096-1; ++i) xbp_direct_span[i] = xbp_direct_span[(XBP_KSEG>>12)+i] = 8192;
    constants();
    for (u32 j = 0; j < COUNT(cases); ++j) if (!verify(cases+j)) return 1;
    for (u32 j = 0; j < COUNT(cases); ++j) if (!plants(cases+j)) return 2;
#ifdef HAVE_CONVERSIONS
    for (u32 j = 0; j < COUNT(conversions); ++j)
        if (!conversion(conversions[j].native,conversions[j].tx)) return 7;
#endif
#ifdef HAVE_EXITS
    for (u32 j = 0; j < COUNT(exits); ++j)
        if (!math_exit(exits[j].native,exits[j].tx)) return 8;
#endif
    if (argc > 1) for (u32 j = 0; j < COUNT(cases); ++j) bench(cases+j);
    return 0;
}
