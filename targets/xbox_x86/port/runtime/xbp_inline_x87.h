/* Port-only fast paths. Keep the physical registers in their original 80-bit
 * format, including popped registers (observable through FNSAVE and MMX). */
#ifndef XBP_INLINE_X87_H
#define XBP_INLINE_X87_H
#include "xb_rt.h"
#include <math.h>
#include <string.h>
unsigned __int64 _umul128(unsigned __int64, unsigned __int64, unsigned __int64 *);
#pragma intrinsic(_umul128)

static __forceinline XbF80 *xbp_st(XbCpu *c, u32 i)
{
    u32 k = (c->ftop + i) & 7u;
    if (c->fempty & (1u << k)) xb_x87_stop(c, "x87 stack underflow");
    return c->st + k;
}

static __forceinline void xbp_push(XbCpu *c, XbF80 v)
{
    u32 k = (c->ftop - 1u) & 7u;
    if (!(c->fempty & (1u << k))) xb_x87_stop(c, "x87 stack overflow");
    c->ftop = k;
    c->st[k] = v;
    c->fempty &= ~(1u << k);
    c->fsw &= ~XF_C1;
}

static __forceinline void xbp_pop(XbCpu *c)
{
    (void)xbp_st(c, 0);
    c->fempty |= 1u << c->ftop;
    c->ftop = (c->ftop + 1u) & 7u;
}

static __forceinline void xbp_ldst(XbCpu *c, u32 i)
{
    xbp_push(c, *xbp_st(c, i));
}

static __forceinline void xbp_stst(XbCpu *c, u32 i)
{
    u32 k = (c->ftop + i) & 7u;
    c->st[k] = *xbp_st(c, 0);
    c->fempty &= ~(1u << k);
    c->fsw &= ~XF_C1;
}

static __forceinline int xbp_decode32(u32 bits, XbF80 *v)
{
    u32 e = (bits >> 23) & 255u;
    v->se = (bits >> 16) & 0x8000u;
    if (e - 1u < 254u) {
        v->sig = (1ull << 63) | ((u64)bits << 40);
        v->se |= e + 16256u;
        return 1;
    }
    v->sig = 0;
    return !(bits << 1);
}

static __forceinline void xbp_ld32(XbCpu *c, u32 bits)
{
    XbF80 v;
    if (xbp_decode32(bits, &v)) xbp_push(c, v);
    else xb_fld32(c, bits);
}

static __forceinline u32 xbp_st32(XbCpu *c)
{
    XbF80 v = *xbp_st(c, 0);
    u32 sign = (v.se & 0x8000u) << 16;
    u32 e = (v.se & 0x7fffu) - 16256u;
    if (e - 1u < 253u && (v.sig >> 63) && !(c->fcw & 0xc00u)) {
        u64 tail = v.sig & 0xffffffffffull;
        u32 q = (u32)(v.sig >> 40);
        u32 up = (u32)((tail + 0x7fffffffffull + (q & 1u)) >> 40);
        c->fsw = (c->fsw & ~XF_C1) | (tail ? XF_PE : 0u) | (up << 9);
        return sign | (((e - 1u) << 23) + q + up);
    }
    if (!v.sig && !(v.se & 0x7fffu)) {
        c->fsw &= ~XF_C1;
        return sign;
    }
    return xb_fst32(c);
}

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
    u64 hi, lo = _umul128(q.sig, b.sig, &hi);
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

static __forceinline void xbp_sqrt(XbCpu *c)
{
    XbF80 *p = xbp_st(c, 0), a = *p;
    if ((c->fcw & 0xf00u) != 0x200u || a.se - 15361u > 2045u ||
        !(a.sig >> 63) || (a.sig & 2047u)) {
        xb_fsqrt(c);
        return;
    }
    XbF80 q = xbp_normal(sqrt(xbp_double(a)));
    xbp_residual(c, q, q, a);
    *p = q;
}

static __forceinline void xbp_ldc(XbCpu *c, u32 which)
{
    XbF80 v = {0};
    if (which == 0) {
        v.sig = 1ull << 63;
        v.se = 16383u;
    } else if (which != 6) {
        xb_fldc(c, which);
        return;
    }
    xbp_push(c, v);
}

static __forceinline u64 xbp_st64(XbCpu *c)
{
    XbF80 v = *xbp_st(c, 0);
    u32 e = v.se & 0x7fffu;
    u64 sign = (u64)(v.se & 0x8000u) << 48;
    if (e - 15361u < 2046u && (v.sig >> 63) && !(v.sig & 2047u)) {
        c->fsw &= ~XF_C1;
        return sign | ((u64)(e - 15360u) << 52) | ((v.sig << 1) >> 12);
    }
    if (!e && !v.sig) {
        c->fsw &= ~XF_C1;
        return sign;
    }
    return xb_fst64(c);
}

static __forceinline void xbp_chs(XbCpu *c)
{
    xbp_st(c, 0)->se ^= 0x8000u;
    c->fsw &= ~XF_C1;
}

static __forceinline void xbp_ild(XbCpu *c, s64 value)
{
    if (value && value == (s32)value) xbp_push(c, xbp_normal((double)(s32)value));
    else if (!value) xbp_ldc(c, 6u);
    else xb_fild(c, value);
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

/* Only round-to-nearest, 53-bit operands. A nonzero extended exponent with
 * the integer bit clear is not a normal and must go to the full decoder. */
static __forceinline int xbp_arithmetic(XbCpu *c, u32 op, XbF80 *p, XbF80 b)
{
    XbF80 a = *p;
    u32 ea = a.se & 0x7fffu, eb = b.se & 0x7fffu;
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
    u64 hi, lo = _umul128(a.sig, b.sig, &hi);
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

static __forceinline void xbp_op_st(XbCpu *c, u32 op, u32 dst, u32 src)
{
    XbF80 *p = xbp_st(c, dst);
    if (!xbp_arithmetic(c, op, p, *xbp_st(c, src))) xb_fop_st(c, op, dst, src);
}

static __forceinline void xbp_op_m32(XbCpu *c, u32 op, u32 bits)
{
    XbF80 b;
    if (!xbp_decode32(bits, &b) || !xbp_arithmetic(c, op, xbp_st(c, 0), b)) xb_fop_m32(c, op, bits);
}

/* The exponent and explicit significand order normal magnitudes directly.
 * Compare signed zeros as equal. NaNs, denormals and invalid encodings need
 * the reference exception rules. */
static __forceinline int xbp_compare(XbCpu *c, XbF80 a, XbF80 b)
{
    u32 ea = a.se & 0x7fffu, eb = b.se & 0x7fffu;
    if ((a.sig ? ea - 1u >= 0x7ffeu || !(a.sig >> 63) : ea != 0) ||
        (b.sig ? eb - 1u >= 0x7ffeu || !(b.sig >> 63) : eb != 0)) return 0;
    u32 flags;
    if ((!a.sig && !b.sig) || (a.se == b.se && a.sig == b.sig)) flags = XF_C3;
    else if ((a.se ^ b.se) & 0x8000u) flags = (a.se & 0x8000u) ? XF_C0 : 0;
    else {
        int less = ea == eb ? a.sig < b.sig : ea < eb;
        flags = less != (int)(a.se >> 15) ? XF_C0 : 0;
    }
    c->fsw = (c->fsw & ~XF_CC) | flags;
    return 1;
}

static __forceinline void xbp_com_st(XbCpu *c, u32 i, u32 quiet)
{
    XbF80 a = *xbp_st(c, 0);
    if (!xbp_compare(c, a, *xbp_st(c, i))) xb_fcom_st(c, i, quiet);
}

static __forceinline void xbp_com_m32(XbCpu *c, u32 bits)
{
    XbF80 b;
    if (!xbp_decode32(bits, &b) || !xbp_compare(c, *xbp_st(c, 0), b)) xb_fcom_m32(c, bits);
}

static __forceinline u32 xbp_status(const XbCpu *c)
{
    return (c->fsw | (c->ftop << 11)) & 0xffffu;
}

#define xb_fld32 xbp_ld32
#define xb_fst32 xbp_st32
#define xb_fldst xbp_ldst
#define xb_fstst xbp_stst
#define xb_fpop xbp_pop
#define xb_fop_st xbp_op_st
#define xb_fop_m32 xbp_op_m32
#define xb_fcom_st xbp_com_st
#define xb_fcom_m32 xbp_com_m32
#define xb_fnstsw xbp_status
#define xb_fsqrt xbp_sqrt
#define xb_fldc xbp_ldc
#define xb_fst64 xbp_st64
#define xb_fchs xbp_chs
#define xb_fild xbp_ild
#endif
