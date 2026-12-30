/* Inline x87 arithmetic for xbp_inline_x87.h: round to nearest, precision
 * control 24 or 53, normal or zero operands. Anything else returns 0 and the
 * caller runs the reference kernel (runtime/xb_x87.c). */
#ifndef XBP_X87_ARITH_H
#define XBP_X87_ARITH_H
#include "xb_rt.h"
#include <math.h>
#include <string.h>
#include <intrin.h>
#ifdef _M_IX86
/* The 32-bit compiler lacks _umul128. Carry the middle limbs separately. */
static inline u64 xbp_mul_wide(u64 a, u64 b, u64 *high)
{
    u64 ll = (u64)(u32)a * (u32)b, lh = (u64)(u32)a * (b >> 32);
    u64 hl = (a >> 32) * (u32)b, hh = (a >> 32) * (b >> 32);
    u64 middle = (ll >> 32) + (u32)lh + (u32)hl;
    *high = hh + (lh >> 32) + (hl >> 32) + (middle >> 32);
    return (middle << 32) | (u32)ll;
}
#else
#define xbp_mul_wide _umul128
#endif

/* xbp_x87_wide.c: precision control 24 with operands beyond binary32
 * (binary64 and integer loads, exponents outside binary32's range) and the
 * binary64 and integer memory forms, out of line to keep translated units
 * small. Each falls back to the reference kernel itself. */
int xbp_arith_wide(XbCpu *c, u32 op, XbF80 *p, XbF80 b);
void xbp_sqrt_wide(XbCpu *c);
void xbp_op_m64(XbCpu *c, u32 op, u64 bits);
void xbp_op_int(XbCpu *c, u32 op, s32 value);
void xbp_com_m64(XbCpu *c, u64 bits);
void xbp_com_int(XbCpu *c, s32 value);

static __forceinline double xbp_double(XbF80 v)
{
    u64 bits = ((u64)(v.se & 0x8000u) << 48) | ((u64)((v.se & 0x7fffu) - 15361u) << 52);
    double d;
    bits += v.sig >> 11;
    memcpy(&d, &bits, sizeof d);
    return d;
}

static __forceinline XbF80 xbp_normal(double x)
{
    u64 bits;
    XbF80 v;
    memcpy(&bits, &x, sizeof bits);
    v.sig = (bits << 11) | (1ull << 63);
    v.se = ((u32)(bits >> 48) & 0x8000u) | (15360u + ((u32)(bits >> 52) & 2047u));
    return v;
}

/* Recover PE and C1 by comparing |rounded result * divisor| to the
 * numerator, or the square to the radicand. All three significands have
 * 11 trailing zeros, so normalizing the 128-bit product loses no bits. */
static __forceinline void xbp_residual(XbCpu *c, XbF80 q, XbF80 b, XbF80 a)
{
    u64 hi, lo = xbp_mul_wide(q.sig, b.sig, &hi);
    u32 e = (q.se & 0x7fffu) + (b.se & 0x7fffu) - 16382u;
    if (!(hi >> 63)) {
        hi = (hi << 1) | (lo >> 63);
        lo <<= 1;
        e--;
    }
    u32 ea = a.se & 0x7fffu;
    int up = e != ea ? e > ea : hi > a.sig || (hi == a.sig && lo);
    c->fsw = (c->fsw & ~XF_C1) | (e != ea || hi != a.sig || lo ? XF_PE : 0u) | (up ? XF_C1 : 0u);
}

/* Precision control 24 with round to nearest is Direct3D's setting for the
 * title's threads. For binary32 operands binary64 has 53 >= 2 * 24 + 2 bits,
 * so rounding the binary64 sum, difference, product, quotient or square root
 * once more to binary32 gives the correctly rounded result. The x87 keeps its
 * extended exponent at PC 24: only binary32-normal operands, and results a
 * binade inside binary32's normal range, take these paths. */
static __forceinline int xbp_float24(XbF80 v)
{
    return !(v.sig & 0xffffffffffull) && (v.sig >> 63) && (v.se & 0x7fffu) - 16257u < 254u;
}

static __forceinline int xbp_range24(double r)
{
    double m = fabs(r);
    return m >= 2.350988701644575e-38 && m < 1.7014118346046923e38;
}

/* With |x| >= |y|, FastTwoSum recovers the signed rounding error exactly.
 * Keep headroom at both ends so even the residual is normal or zero. */
static __forceinline void xbp_sum(XbCpu *c, XbF80 *p, XbF80 a, XbF80 b, u32 op)
{
    double x = xbp_double(a), y = xbp_double(b);
    if (op == XB_FSUB) y = -y;
    if (op == XB_FSUBR) x = -x;
    if ((a.se & 0x7fffu) < (b.se & 0x7fffu) ||
        (!((a.se ^ b.se) & 0x7fffu) && a.sig < b.sig)) {
        double t = x; x = y; y = t;
    }
    double z = x + y, error = y - (z - x);
    u64 bits;
    memcpy(&bits, &z, sizeof bits);
    p->sig = z == 0 ? 0 : (bits << 11) | (1ull << 63);
    p->se = z == 0 ? 0 : ((u32)(bits >> 48) & 0x8000u) | (15360u + ((u32)(bits >> 52) & 2047u));
    c->fsw = (c->fsw & ~XF_C1) | (error != 0 ? XF_PE | (((error < 0) != (z < 0)) ? XF_C1 : 0u) : 0u);
}

/* The sum and product of binary32-normal operands: TwoSum gives the binary64
 * sum's exact error, a product of two 24-bit significands is exact. Unless
 * the binary64 value is already a binary32 value, it rounds in its own
 * direction; otherwise only the error says whether the result is exact. */
static __forceinline int xbp_round24(XbCpu *c, XbF80 *p, double r, double error)
{
    if (!xbp_range24(r)) return 0;
    double g = (float)r;
    int up = g != r ? fabs(g) > fabs(r) : error != 0 && (error < 0) != (g < 0);
    *p = xbp_normal(g);
    c->fsw = (c->fsw & ~XF_C1) | (g != r || error != 0 ? XF_PE : 0u) | (up ? XF_C1 : 0u);
    return 1;
}

static __forceinline int xbp_arith24(XbCpu *c, u32 op, XbF80 *p, XbF80 b)
{
    XbF80 a = *p;
    if (!xbp_float24(a) || !xbp_float24(b)) return 0;
    if (op == XB_FSUBR || op == XB_FDIVR) {
        XbF80 t = a;
        a = b;
        b = t;
        op = op == XB_FSUBR ? XB_FSUB : XB_FDIV;
    }
    double x = xbp_double(a), y = xbp_double(b), r, error = 0;
    if (op == XB_FDIV) {
        r = x / y;
        if (!xbp_range24(r)) return 0;
        XbF80 q = xbp_normal((double)(float)r);
        xbp_residual(c, q, b, a);
        *p = q;
        return 1;
    }
    if (op == XB_FMUL) r = x * y;
    else {
        if (op == XB_FSUB) y = -y;
        else if (op != XB_FADD) return 0;
        r = x + y;
        double t = r - x;
        error = (x - (r - t)) + (y - t);
    }
    return xbp_round24(c, p, r, error);
}

/* The next instruction overwrites C1. PE is sticky, so only skip
 * residuals after it has already been set. Normal ranges leave enough
 * headroom for cancellation, division and multiplication. */
static __forceinline int xbp_noc1(XbCpu *c, u32 op, XbF80 *p, XbF80 b)
{
    XbF80 a = *p;
    int single = (c->fcw & 0xf3fu) == 0x3fu;
    if (!(c->fsw & XF_PE) || (!single && (c->fcw & 0xf3fu) != 0x23fu)) return 0;
    if (single) {
        if (!xbp_float24(a) || !xbp_float24(b)) return 0;
    } else if (((a.sig | b.sig) & 2047u) || !((a.sig & b.sig) >> 63) ||
               (a.se & 0x7fffu) - 15883u > 1000u || (b.se & 0x7fffu) - 15883u > 1000u) return 0;
    double x = xbp_double(a), y = xbp_double(b), z;
    switch (op) {
    case XB_FADD: z = x + y; break;
    case XB_FSUB: z = x - y; break;
    case XB_FSUBR: z = y - x; break;
    case XB_FMUL: z = x * y; break;
    case XB_FDIV: z = x / y; break;
    case XB_FDIVR: z = y / x; break;
    default: return 0;
    }
    if (single) {
        if (!xbp_range24(z)) return 0;
        z = (float)z;
    } else if (!z) return 0;
    *p = xbp_normal(z);
    return 1;
}

/* Only round-to-nearest, 53-bit operands. A nonzero extended exponent with
 * the integer bit clear is not a normal and must go to the full decoder.
 * PC 24 operands outside binary32's normal range, binary64 or integer
 * operands and quotients a binade outside it go to xbp_x87_wide.c. */
static __forceinline int xbp_arithmetic(XbCpu *c, u32 op, XbF80 *p, XbF80 b)
{
    XbF80 a = *p;
    u32 ea = a.se & 0x7fffu, eb = b.se & 0x7fffu;
    if (!(c->fcw & 0xf00u)) return xbp_arith24(c, op, p, b) || xbp_arith_wide(c, op, p, b);
    if ((c->fcw & 0xf00u) != 0x200u || ((a.sig | b.sig) & 2047u)) return 0;
    if (op == XB_FDIV || op == XB_FDIVR) {
        /* Restrict both operands so the quotient is a normal binary64. */
        if (ea - 15883u > 1000u || eb - 15883u > 1000u || !((a.sig & b.sig) >> 63)) return 0;
        if (op == XB_FDIVR) {
            XbF80 t = a;
            a = b;
            b = t;
        }
        XbF80 q = xbp_normal(xbp_double(a) / xbp_double(b));
        xbp_residual(c, q, b, a);
        *p = q;
        return 1;
    }
    if (!a.sig || !b.sig) {
        if ((a.sig ? ea - 1u >= 0x7ffeu || !(a.sig >> 63) : ea != 0) ||
            (b.sig ? eb - 1u >= 0x7ffeu || !(b.sig >> 63) : eb != 0)) return 0;
        if (op == XB_FMUL) {
            p->sig = 0;
            p->se = (a.se ^ b.se) & 0x8000u;
        } else if (op == XB_FADD || op == XB_FSUB || op == XB_FSUBR) {
            if (op == XB_FSUB) b.se ^= 0x8000u;
            if (op == XB_FSUBR) a.se ^= 0x8000u;
            *p = a.sig ? a : b;
            if (!a.sig && !b.sig) p->se = a.se & b.se;
        } else return 0;
        c->fsw &= ~XF_C1;
        return 1;
    }
    if (!((a.sig & b.sig) >> 63)) return 0;
    if (op != XB_FMUL) {
        if ((op != XB_FADD && op != XB_FSUB && op != XB_FSUBR) ||
            ea - 15483u > 1800u || eb - 15483u > 1800u) return 0;
        xbp_sum(c, p, a, b, op);
        return 1;
    }
    if (ea - 1u >= 0x7ffeu || eb - 1u >= 0x7ffeu) return 0;
    /* One native wide multiply supplies the exact rounding direction for C1.
     * Even a product of two binary32 inputs can exceed binary32's range. */
    u64 hi, lo = xbp_mul_wide(a.sig, b.sig, &hi);
    u32 exp = ea + eb - 16382u;
    if (!(hi >> 63)) { hi <<= 1; exp--; }
    if (exp - 1u >= 0x7ffdu) return 0;
    u64 tail = (hi & 2047u) | (lo != 0);
    u32 up = (u32)((tail + 1023u + ((hi >> 11) & 1u)) >> 11);
    hi = (hi & ~2047ull) + ((u64)up << 11);
    if (!hi) { hi = 1ull << 63; exp++; }
    p->sig = hi;
    p->se = ((a.se ^ b.se) & 0x8000u) | exp;
    c->fsw = (c->fsw & ~XF_C1) | (tail ? XF_PE : 0u) | (up << 9);
    return 1;
}
#endif
