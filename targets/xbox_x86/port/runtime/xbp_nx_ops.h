/* The x87 instructions and guest accessors of a native library answer (xbp_nx.h), one for each translated form
 * xbp_native_lib.py rewrites. Each mirrors its xb_x87.c instruction: the same stack checks, the same C1, the same
 * physical slot written; a case the double model cannot answer exactly sets x->bad. */
#ifndef XBP_NX_OPS_H
#define XBP_NX_OPS_H

#define NX_TICK() do { if (++xnx_->ticks >= xnx_->room || xnx_->bad) goto nx_abort; } while (0)

static __forceinline u32 nx_rd8(Nx *x, u32 a) { return nx_rd(x, a, 1u); }
static __forceinline u32 nx_rd16(Nx *x, u32 a) { return nx_rd(x, a, 2u); }
static __forceinline u32 nx_rd32(Nx *x, u32 a) { return nx_rd(x, a, 4u); }
static __forceinline u64 nx_rd64(Nx *x, u32 a) { return ((u64)nx_rd(x, a + 4u, 4u) << 32) | nx_rd(x, a, 4u); }
static __forceinline void nx_wr8(Nx *x, u32 a, u32 v) { (void)nx_wr(x, a, 1u, v & 0xffu); }
static __forceinline void nx_wr16(Nx *x, u32 a, u32 v) { (void)nx_wr(x, a, 2u, v & 0xffffu); }
static __forceinline void nx_wr32(Nx *x, u32 a, u32 v) { (void)nx_wr(x, a, 4u, v); }

static __forceinline void nx_fld32(Nx *x, u32 bits) { nx_push(x, nx_f32(x, bits)); }
static __forceinline void nx_fld64(Nx *x, u64 bits) { nx_push(x, nx_f64(x, bits)); }
static __forceinline void nx_fldst(Nx *x, u32 i) { nx_push(x, x->r[nx_reg(x, i)]); }

static __forceinline void nx_fldc(Nx *x, u32 which)
{
    if (which != 0u && which != 6u) nx_fail(x, NX_OPERAND);
    nx_push(x, which == 0u ? 1.0 : 0.0);
}

static __forceinline void nx_fild(Nx *x, s64 v)
{
    if (v > ((s64)1 << 53) || v < -((s64)1 << 53)) nx_fail(x, NX_RANGE);
    nx_push(x, (double)v);
}

static __forceinline u32 nx_fst32(Nx *x)
{
    double d = x->r[nx_reg(x, 0)];
    float f = (float)d;
    u32 bits;
    nx_set1(x, fabs((double)f) > fabs(d));
    memcpy(&bits, &f, 4);
    return bits;
}

static __forceinline u64 nx_fst64(Nx *x)
{
    u64 bits;
    memcpy(&bits, &x->r[nx_reg(x, 0)], 8);
    nx_set1(x, 0);
    return bits;
}

static __forceinline void nx_fstst(Nx *x, u32 i)
{
    double d = x->r[nx_reg(x, 0)];
    nx_put(x, (x->top + i) & 7u, d);
    nx_set1(x, 0);
}

/* fist under round to nearest (nx_begin's control word): the host conversion rounds the same way and raises PE. */
static __forceinline u64 nx_fist(Nx *x, u32 bits)
{
    double d = x->r[nx_reg(x, 0)];
    double lim = bits == 16u ? 32767.0 : bits == 32u ? 2147483647.0 : 4611686018427387904.0;
    if (!(fabs(d) <= lim)) return nx_fail(x, NX_RANGE), 0;
#ifdef _M_IX86
    if (bits == 64u) return nx_fail(x, NX_RANGE), 0; /* reference x87 conversion */
    s64 q = _mm_cvtsd_si32(_mm_set_sd(d));
#else
    s64 q = _mm_cvtsd_si64(_mm_set_sd(d));
#endif
    nx_set1(x, fabs((double)q) > fabs(d));
    return (u64)q;
}

static __forceinline void nx_fop_st(Nx *x, u32 op, u32 dst, u32 src)
{
    u32 k = nx_reg(x, dst);
    nx_arith(x, k, op, x->r[nx_reg(x, src)]);
}

static __forceinline void nx_fop_m32(Nx *x, u32 op, u32 bits)
{
    double b = nx_f32(x, bits);
    nx_arith(x, nx_reg(x, 0), op, b);
}

static __forceinline void nx_fop_m64(Nx *x, u32 op, u64 bits)
{
    double b = nx_f64(x, bits);
    nx_arith(x, nx_reg(x, 0), op, b);
}

static __forceinline void nx_ffree(Nx *x, u32 i) { x->empty |= 1u << ((x->top + i) & 7u); }

static __forceinline void nx_fxch(Nx *x, u32 i)
{
    u32 a = nx_reg(x, 0), b = nx_reg(x, i);
    double t = x->r[a];
    nx_put(x, a, x->r[b]);
    nx_put(x, b, t);
    nx_set1(x, 0);
}

static __forceinline void nx_fchs(Nx *x)
{
    u32 k = nx_reg(x, 0);
    nx_put(x, k, -x->r[k]);
    nx_set1(x, 0);
}

static __forceinline void nx_fabs(Nx *x)
{
    u32 k = nx_reg(x, 0);
    nx_put(x, k, fabs(x->r[k]));
    nx_set1(x, 0);
}

static __forceinline void nx_fop_int(Nx *x, u32 op, s32 v) { nx_arith(x, nx_reg(x, 0), op, (double)v); }

/* fcom, fucom, ftst: the model holds no NaN, so the result is ordered; C0, C2, C3 are set and C1 cleared. */
static __forceinline void nx_cmp(Nx *x, double b)
{
    double a = x->r[nx_reg(x, 0)];
    x->cc = a > b ? 0u : a < b ? XF_C0 : XF_C3;
    x->cc_set = 1;
    nx_set1(x, 0);
}
static __forceinline void nx_fcom_st(Nx *x, u32 i, u32 quiet) { (void)quiet; nx_cmp(x, x->r[nx_reg(x, i)]); }
static __forceinline void nx_fcom_m32(Nx *x, u32 bits) { nx_cmp(x, nx_f32(x, bits)); }
static __forceinline void nx_fcom_m64(Nx *x, u64 bits) { nx_cmp(x, nx_f64(x, bits)); }
static __forceinline void nx_fcom_int(Nx *x, s32 v) { nx_cmp(x, (double)v); }
static __forceinline void nx_ftst(Nx *x) { nx_cmp(x, 0.0); }

/* fcomi: ZF in bit 6, PF in bit 2, CF in bit 0; C1 cleared, C0, C2, C3 kept. */
static __forceinline u32 nx_fcomi(Nx *x, u32 i, u32 quiet)
{
    double a = x->r[nx_reg(x, 0)], b = x->r[nx_reg(x, i)];
    (void)quiet;
    nx_set1(x, 0);
    return a == b ? 0x40u : a < b ? 0x01u : 0u;
}

static __forceinline u32 nx_fnstsw(Nx *x) { return (nx_fsw_now(x) | (x->top << 11)) & 0xffffu; }

/* fsqrt of a negative number raises IE: not answered here. */
static __forceinline void nx_fsqrt(Nx *x)
{
    u32 k = nx_reg(x, 0);
    double a = x->r[k], z;
    if (a < 0) nx_fail(x, NX_OPERAND);
    z = sqrt(a);
    x->last = NX_LAST_SQRT, x->la = a, x->lz = z;
    z = nx_round(x, a, 0, z);
    nx_put(x, k, z);
}

/* xbp_x87_pair.h's fld m32 / op m32 / fstp m32, by its reference sequence. */
static __forceinline void nx_binary_store(Nx *x, u32 bits, u32 op, u32 addr, u32 dst)
{
    nx_fld32(x, bits);
    nx_fop_m32(x, op, nx_rd32(x, addr));
    nx_wr32(x, dst, nx_fst32(x));
    nx_fpop(x);
}

/* The wrapper xbp_native_lib.py writes for each routine: one counter block per routine, linked on first use. */
#define NX_CAL 48u /* calls timed per path before the faster one is kept */
enum { NX_PICK_MEASURE, NX_PICK_NATIVE, NX_PICK_TX };
typedef struct XbpNxStat {
    u32 addr, linked;
    const char *name;
    u64 calls, native, checked, why[NX_REASONS];
    struct XbpNxStat *next;
    u32 pick, ncal[2];          /* 0 measuring, 1 native, 2 translated; samples taken per path */
    u32 cyc[2][NX_CAL];         /* cycles per call while measuring: [0] native, [1] translated */
} XbpNxStat;

extern int xbp_nx_mode; /* -1 not read yet, 0 off, 1 on (measured), 2 check, 3 native (always, no measuring) */
void xbp_nx_init(int fallback);
void xbp_nx_link(XbpNxStat *s);
typedef int (*XbpNxFn)(XbCpu *c, XbpNxStat *s, Nx *x);
void xbp_nx_check(XbCpu *c, XbpNxStat *s, Nx *x, XbpNxFn nx, void (*tx)(XbCpu *c));
void xbp_nx_slow(XbCpu *c, XbpNxStat *s, Nx *x, XbpNxFn nx, void (*tx)(XbCpu *c), int fallback);
void xbp_nx_time(XbpNxStat *s, u32 path, u64 cycles); /* path 0 native, 1 translated */
#endif
