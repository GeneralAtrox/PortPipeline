/* Port-only fast paths. Keep the physical registers in their original 80-bit
 * format, including popped registers (observable through FNSAVE and MMX). */
#ifndef XBP_INLINE_X87_H
#define XBP_INLINE_X87_H
#include "xbp_x87_arith.h"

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

/* A binary32 denormal loads normalized, with DE (runtime/xb_x87.c, quiet_load). */
static __forceinline void xbp_ld32(XbCpu *c, u32 bits)
{
    XbF80 v;
    unsigned long top;
    if (xbp_decode32(bits, &v)) xbp_push(c, v);
    else if (!(bits & 0x7f800000u) && _BitScanReverse(&top, bits & 0x7fffffu)) {
        v.sig = (u64)(bits & 0x7fffffu) << (63 - top);
        v.se |= 16234u + top;
        xbp_push(c, v);
        c->fsw |= XF_DE;
    } else xb_fld32(c, bits);
}

static __forceinline int xbp_decode64(u64 bits, XbF80 *v)
{
    u32 e = (u32)(bits >> 52) & 2047u;
    v->se = (u32)(bits >> 48) & 0x8000u;
    if (e - 1u < 2046u) {
        v->sig = (1ull << 63) | (bits << 11);
        v->se |= e + 15360u;
        return 1;
    }
    v->sig = 0;
    return !(bits << 1);
}

static __forceinline void xbp_ld64(XbCpu *c, u64 bits)
{
    XbF80 v;
    if (xbp_decode64(bits, &v)) xbp_push(c, v);
    else xb_fld64(c, bits);
}

/* An integer operand: exact in binary64 up to 2^53. */
static __forceinline XbF80 xbp_from_int(s64 value)
{
    XbF80 v;
    if (value) return xbp_normal((double)value);
    v.sig = 0;
    v.se = 0;
    return v;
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

static __forceinline void xbp_sqrt(XbCpu *c)
{
    XbF80 *p = xbp_st(c, 0), a = *p;
    if (!(c->fcw & 0xf00u) && xbp_float24(a) && !(a.se & 0x8000u)) {
        XbF80 q = xbp_normal((double)(float)sqrt(xbp_double(a)));
        xbp_residual(c, q, q, a);
        *p = q;
        return;
    }
    if ((c->fcw & 0xf00u) != 0x200u || a.se - 15361u > 2045u ||
        !(a.sig >> 63) || (a.sig & 2047u)) {
        if (c->fcw & 0xf00u) xb_fsqrt(c);
        else xbp_sqrt_wide(c);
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
    if (value && (u64)value + (1ull << 53) <= (2ull << 53)) xbp_push(c, xbp_normal((double)value));
    else if (!value) xbp_ldc(c, 6u);
    else xb_fild(c, value);
}

static __forceinline void xb_fop_noc1_st(XbCpu *c, u32 op, u32 dst, u32 src)
{
    XbF80 *p = xbp_st(c, dst), b = *xbp_st(c, src);
    if (!xbp_noc1(c, op, p, b) && !xbp_arithmetic(c, op, p, b)) xb_fop_st(c, op, dst, src);
}

static __forceinline void xb_fop_noc1_m32(XbCpu *c, u32 op, u32 bits)
{
    XbF80 b;
    XbF80 *p = xbp_st(c, 0);
    if (!xbp_decode32(bits, &b) || (!xbp_noc1(c, op, p, b) && !xbp_arithmetic(c, op, p, b)))
        xb_fop_m32(c, op, bits);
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
#define xb_fld64 xbp_ld64
#define xb_fop_m64 xbp_op_m64
#define xb_fop_int xbp_op_int
#define xb_fcom_m64 xbp_com_m64
#define xb_fcom_int xbp_com_int
#endif
