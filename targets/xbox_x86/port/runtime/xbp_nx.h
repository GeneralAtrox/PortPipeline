/* Native x87 answers (tools/xbp_native_lib.py for matched library routines, tools/xbp_native_x87.py for regions of
 * the game's own functions): translated text runs a second time with the x87 calls answered in host double instead
 * of 80-bit integer emulation.
 *
 * PC 24 rounds each guarded operation separately. For PC 53 the control word is 0x027F (53-bit precision, round to nearest, every exception masked),
 * every memory operand is a finite normal number or zero, and the host raised none of IE, DE, ZE, OE or UE while the
 * code ran. Then every intermediate stayed a normal double, so the x87's wider exponent made no difference, each
 * result was rounded once to the same 53 bits, and the stores, compares and integer conversions are the same IEEE
 * operations; the host's PE flag is the x87's PE flag. Anything else (another control word, an operand or register
 * that is not a double, a host flag other than PE, a slow tick, a page outside the direct span, a full undo log)
 * aborts: every guest write is undone from the log and the translation answers instead.
 *
 * What the native code leaves is the whole architectural state the translation leaves: the eight registers, the six
 * flags, every guest byte it wrote (dead stack included), the eight physical x87 slots (popped ones keep their last
 * value), TOP, the empty bits, the status word's condition codes, PE and C1, and the backward-jump count.
 *
 * Per-call cost: no MXCSR write on the common path. The host's sticky flags are cleared on entry only when one of
 * them would hide this call's result (IE..UE always; PE only while the guest's own PE is still clear), and are left
 * as they are on exit: no host code reads them. */
#ifndef XBP_NX_H
#define XBP_NX_H
#include <emmintrin.h>
#include <math.h>
#include <string.h>
#include <intrin.h>
#include "xb_rt.h"
#include "xbp_ram_fast.h"

extern u16 xbp_direct_span[1u << 20];

enum { NX_OK, NX_FCW, NX_STACK, NX_OPERAND, NX_HOSTFLAG, NX_TICKS, NX_MEMORY, NX_LOG_FULL, NX_RANGE, NX_C1,
       NX_HOSTMODE, NX_REASONS };
enum { NX_LAST_NONE, NX_LAST_SET, NX_LAST_ADD, NX_LAST_MUL, NX_LAST_DIV, NX_LAST_SQRT };
#define NX_LOG 256u

typedef struct NxUndo {
    u32 a, w, old;
} NxUndo;

typedef struct Nx {
    double r[8];                 /* by physical slot, as XbCpu.st */
    u32 top, empty, written, opaque;
    u32 bad, csr, ticks, room, n, single;
    u32 fsw, last, c1, cc, cc_set; /* fsw on entry; the last C1 writer; C0, C2, C3 of the last compare */
    double la, lb, lz;
    NxUndo log[NX_LOG];
} Nx;

u32 xbp_ticks_room(void);
void xbp_ticks_add(u32 n);

static __forceinline int nx_span(u32 a, u32 w) { return (a & 4095u) + w <= xbp_direct_span[a >> 12]; }
static __forceinline u8 *nx_host(u32 a) { return xbp_mem + (a & 0x07FFFFFFu); }

static __forceinline u32 nx_rd(Nx *x, u32 a, u32 w)
{
    u32 v = 0;
    if (!nx_span(a, w)) {
        x->bad = x->bad ? x->bad : NX_MEMORY;
        return 0;
    }
    memcpy(&v, nx_host(a), w);
    return v;
}

static __forceinline int nx_wr(Nx *x, u32 a, u32 w, u32 v)
{
    if (x->bad) return 0;
    if (!nx_span(a, w)) return (x->bad = NX_MEMORY), 0;
    if (x->n == NX_LOG) return (x->bad = NX_LOG_FULL), 0;
    NxUndo *u = &x->log[x->n++];
    u->a = a, u->w = w, u->old = 0;
    memcpy(&u->old, nx_host(a), w);
    xbp_dirty(nx_host(a), w);
    memcpy(nx_host(a), &v, w);
    return 1;
}

static __forceinline void nx_undo(Nx *x)
{
    while (x->n) {
        NxUndo *u = &x->log[--x->n];
        memcpy(nx_host(u->a), &u->old, u->w);
    }
}

/* An 80-bit register value as a double when it is one exactly (zero or a normal double). */
static __forceinline int nx_from80(XbF80 v, double *out)
{
    u32 e = v.se & 0x7fffu;
    u64 bits;
    if (!e && !v.sig) bits = 0;
    else if (!(v.sig >> 63) || (v.sig & 0x7ffu) || e < 15361u || e > 17406u) return 0;
    else bits = ((u64)(e - 15360u) << 52) | ((v.sig << 1) >> 12);
    bits |= (u64)(v.se & 0x8000u) << 48;
    memcpy(out, &bits, 8);
    return 1;
}

static __forceinline XbF80 nx_to80(double d)
{
    u64 bits, m;
    XbF80 v;
    memcpy(&bits, &d, 8);
    u32 e = (u32)(bits >> 52) & 2047u;
    m = bits & 0xfffffffffffffull;
    v.se = (u32)(bits >> 48) & 0x8000u;
    v.sig = 0;
    if (e) {
        v.se |= e + 15360u;
        v.sig = (1ull << 63) | (m << 11);
    } else if (m) { /* a subnormal double: normal in 80 bits */
        unsigned long hi;
#ifdef _M_IX86
        if (_BitScanReverse(&hi, (u32)(m >> 32))) hi += 32;
        else _BitScanReverse(&hi, (u32)m);
#else
        _BitScanReverse64(&hi, m);
#endif
        v.sig = m << (63 - hi);
        v.se |= 15361u - (52u - (u32)hi);
    }
    return v;
}

/* tick: the code holds backward jumps (NX_TICK), so the room before the next slow tick is needed. */
static __forceinline int nx_begin(Nx *x, const XbCpu *c, u32 tick)
{
    x->bad = 0, x->n = 0, x->ticks = 0, x->written = 0, x->opaque = 0, x->cc_set = 0, x->cc = 0;
    x->last = NX_LAST_NONE, x->c1 = 0, x->fsw = c->fsw;
    x->top = c->ftop & 7u, x->empty = c->fempty & 0xffu;
    x->csr = _mm_getcsr();
    x->single = (c->fcw & 0xf3fu) == 0x03fu;
    if (!x->single && (c->fcw & 0xf3fu) != 0x23fu) return (x->bad = NX_FCW), 0;
    if ((x->csr & 0xffc0u) != 0x1f80u) return (x->bad = NX_HOSTMODE), 0;
    if (x->csr & ((c->fsw & XF_PE) ? 0x1fu : 0x3fu)) _mm_setcsr(x->csr &= ~0x3fu);
    for (u32 k = 0; k < 8u; k++)
        if (!((x->empty >> k) & 1u) && !nx_from80(c->st[k], &x->r[k])) x->opaque |= 1u << k;
    x->room = tick ? xbp_ticks_room() : 0;
    return 1;
}

static __forceinline void nx_fail(Nx *x, u32 why) { x->bad = x->bad ? x->bad : why; }
static __forceinline void nx_set1(Nx *x, u32 c1) { x->last = NX_LAST_SET, x->c1 = c1; }

static __forceinline u32 nx_reg(Nx *x, u32 i)
{
    u32 k = (x->top + i) & 7u;
    if (((x->empty | x->opaque) >> k) & 1u) {
        nx_fail(x, NX_STACK);
        x->r[k] = 0;
    }
    return k;
}

static __forceinline void nx_put(Nx *x, u32 k, double v)
{
    x->r[k] = v;
    x->empty &= ~(1u << k), x->opaque &= ~(1u << k), x->written |= 1u << k;
}

static __forceinline void nx_push(Nx *x, double v)
{
    u32 k = (x->top - 1u) & 7u;
    if (!((x->empty >> k) & 1u)) nx_fail(x, NX_STACK);
    x->top = k;
    nx_put(x, k, v);
    nx_set1(x, 0);
}

static __forceinline void nx_fpop(Nx *x)
{
    (void)nx_reg(x, 0);
    x->empty |= 1u << x->top;
    x->top = (x->top + 1u) & 7u;
}

/* A float or double memory operand the x87 takes without a flag: zero or finite normal. */
static __forceinline double nx_f32(Nx *x, u32 bits)
{
    float f;
    u32 m = bits & 0x7fffffffu;
    if (m && m - 0x800000u >= 0x7f000000u) nx_fail(x, NX_OPERAND);
    memcpy(&f, &bits, 4);
    return (double)f;
}

static __forceinline double nx_f64(Nx *x, u64 bits)
{
    double d;
    u64 e = (bits >> 52) & 2047u;
    if ((bits << 1) && (!e || e == 2047u)) nx_fail(x, NX_OPERAND);
    memcpy(&d, &bits, 8);
    return d;
}

/* Loads do not round to PC. Never silently narrow a double or integer
 * operand, or lose the extended exponent on underflow or overflow. */
static __forceinline int nx_single(double d)
{
    return !d || (fabs(d) >= 0x1p-126 && fabs(d) < 0x1p128 && (double)(float)d == d);
}

static __forceinline double nx_round(Nx *x, double a, double b, double z)
{
    if (!x->single) return z;
    /* A binary64 rounding can change the subsequent binary32 rounding
     * only at a binary32 midpoint. At those ties require single inputs.
     * Never narrow the inputs merely to test eligibility (sticky PE). */
    u64 bits;
    memcpy(&bits, &z, sizeof bits);
    if ((z && !(fabs(z) >= 0x1p-126 && fabs(z) < 0x1p127)) ||
        ((bits & 0x1fffffffull) == 0x10000000ull && (!nx_single(a) || !nx_single(b)))) {
        nx_fail(x, NX_RANGE);
        return 0;
    }
    double q = (float)z;
    /* If binary64 was already exact at PC24 the residual still matters
     * (e.g. 1 + 2^-80). Otherwise the direction is known immediately. */
    if (q != z) nx_set1(x, fabs(q) > fabs(z));
    return q;
}

static __forceinline void nx_arith(Nx *x, u32 k, u32 op, double b)
{
    double a = x->r[k], z;
    switch (op) {
    case XB_FADD: z = a + b; x->last = NX_LAST_ADD, x->la = a, x->lb = b; break;
    case XB_FSUB: z = a - b; x->last = NX_LAST_ADD, x->la = a, x->lb = -b; break;
    case XB_FSUBR: z = b - a; x->last = NX_LAST_ADD, x->la = b, x->lb = -a; break;
    case XB_FMUL: z = a * b; x->last = NX_LAST_MUL, x->la = a, x->lb = b; break;
    case XB_FDIV: z = a / b; x->last = NX_LAST_DIV, x->la = a, x->lb = b; break;
    default: z = b / a; x->last = NX_LAST_DIV, x->la = b, x->lb = a; break;
    }
    z = nx_round(x, a, b, z);
    x->lz = z;
    nx_put(x, k, z);
}

/* C1 of a rounded result: set when its magnitude was rounded up. TwoSum for add; for multiply, divide and square root
 * the exact remainder from Dekker's product, which needs every value well inside the double range. */
static __forceinline u32 nx_up(double z, double err) { return err != 0 && ((err < 0) != (z < 0)); }
static __forceinline void nx_split(double a, double *hi, double *lo)
{
    double t = a * 134217729.0;
    *hi = t - (t - a), *lo = a - *hi;
}
static __forceinline int nx_safe(double v) { return v == 0 || (fabs(v) < 1e300 && fabs(v) > 1e-290); }
static __forceinline double nx_twoprod_err(double a, double b, double p) /* a * b - p, exactly */
{
    double ah, al, bh, bl;
    nx_split(a, &ah, &al), nx_split(b, &bh, &bl);
    return ((ah * bh - p) + ah * bl + al * bh) + al * bl;
}
static __forceinline u32 nx_c1_now(Nx *x)
{
    if (x->last <= NX_LAST_SET) return x->c1;
    double a = x->la, b = x->last == NX_LAST_SQRT ? 0 : x->lb, z = x->lz;
    switch (x->last) {
    case NX_LAST_ADD: {
        double bb = z - a, err = (a - (z - bb)) + (b - bb);
        return nx_up(z, err);
    }
    case NX_LAST_MUL:
        if (!nx_safe(z) || !nx_safe(a) || !nx_safe(b)) return nx_fail(x, NX_C1), 0;
        return nx_up(z, nx_twoprod_err(a, b, z));
    case NX_LAST_DIV: { /* a = z * b + r exactly; z is above the quotient in magnitude when r / b has z's other sign */
        if (!nx_safe(z) || !nx_safe(a) || !nx_safe(b)) return nx_fail(x, NX_C1), 0;
        double p = z * b, r = (a - p) - nx_twoprod_err(z, b, p);
        return r != 0 && (((r < 0) != (b < 0)) != (z < 0));
    }
    case NX_LAST_SQRT: { /* a = z * z + r: z is above the root when r < 0 */
        if (!nx_safe(z) || !nx_safe(a)) return nx_fail(x, NX_C1), 0;
        double p = z * z, r = (a - p) - nx_twoprod_err(z, z, p);
        return r < 0;
    }
    default: return x->c1;
    }
}

/* The status word (without TOP) the translation would hold now. */
static __forceinline u32 nx_fsw_at(Nx *x, u32 before)
{
    u32 f = x->fsw;
    if (x->cc_set) f = (f & ~(XF_C0 | XF_C2 | XF_C3)) | x->cc;
    /* Dekker splitting can itself set host PE. Only guest arithmetic
     * contributes to the sticky status, even across a mid-region FNSTSW. */
    if (x->last != NX_LAST_NONE) f = (f & ~XF_C1) | (nx_c1_now(x) ? XF_C1 : 0u);
    if (x->last >= NX_LAST_MUL && _mm_getcsr() != before) _mm_setcsr(before);
    if (before & 0x20u) f |= XF_PE;
    return f;
}

static __forceinline u32 nx_fsw_now(Nx *x) { return nx_fsw_at(x, _mm_getcsr()); }

int xbp_nx_end(Nx *x, XbCpu *c);
void xbp_nx_abort(Nx *x);
#include "xbp_nx_ops.h"
#endif
