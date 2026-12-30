/* x87 on XbCpu. Undefined condition bits keep their value. */
#define XB_X87_EXACT
#include "xb_rt.h"
#include "xb_x87.h"
#if defined(_MSC_VER) && defined(_M_X64)
#include "xb_x87_ieee.h"
#endif
static XbF80 *reg(XbCpu *c, u32 i)
{
    u32 k = (c->ftop + i) & 7u;
    if ((c->fempty >> k) & 1u) xb_x87_stop(c, "x87 stack underflow");
    return &c->st[k];
}

static void set(XbCpu *c, u32 i, XbF80 v)
{
    u32 k = (c->ftop + i) & 7u;
    c->st[k] = v;
    c->fempty &= ~(1u << k);
}

void xb_fpush(XbCpu *c, XbF80 v)
{
    u32 k = (c->ftop - 1u) & 7u;
    if (!((c->fempty >> k) & 1u)) xb_x87_stop(c, "x87 stack overflow");
    c->ftop = k;
    c->st[k] = v;
    c->fempty &= ~(1u << k);
}

void xb_fpop(XbCpu *c)
{
    (void)reg(c, 0);
    c->fempty |= 1u << c->ftop;
    c->ftop = (c->ftop + 1u) & 7u;
}

/* The end of an instruction: exception flags and C1; C0 C2 C3 stay. */
static void done(XbCpu *c, u32 fl, u32 c1)
{
    c->fsw = (c->fsw & ~XF_C1) | fl | (c1 ? XF_C1 : 0u);
    xb_x87_check(c);
}

/* The same for an instruction that defines all four condition bits. */
static void done_cc(XbCpu *c, u32 fl, u32 cc)
{
    c->fsw = (c->fsw & ~XF_CC) | fl | cc;
    xb_x87_check(c);
}

/* The common binary32 input is exact in extended precision. */
static XbF80 from32(u32 bits, u32 *den)
{
    u32 e = (bits >> 23) & 255u;
    if (e - 1u < 254u) {
        XbF80 v;
        *den = 0;
        v.sig = ((u64)1 << 63) | ((u64)bits << 40);
        v.se = ((bits >> 16) & 0x8000u) | (e + 16256u);
        return v;
    }
    return xbn_from_ieee(bits, 24, 8, den);
}

static XbF80 quiet_load(XbCpu *c, u64 bits, u32 p, u32 eb)
{
    u32 den;
    XbF80 v = p == 24 ? from32((u32)bits, &den) : xbn_from_ieee(bits, p, eb, &den);
    if ((v.se & 0x7fffu) == 0x7fffu && (v.sig << 1) != 0 && !((v.sig >> 62) & 1)) {
        v.sig |= (u64)1 << 62;
        den = XF_IE;
    } else den = den ? XF_DE : 0u;
    xb_fpush(c, v);
    done(c, den, 0);
    return v;
}

void xb_fld32(XbCpu *c, u32 bits) { (void)quiet_load(c, bits, 24, 8); }

void xb_fld64(XbCpu *c, u64 bits) { (void)quiet_load(c, bits, 53, 11); }

void xb_fld80(XbCpu *c, u64 sig, u32 se)
{
    XbF80 v;
    v.sig = sig; v.se = se & 0xffffu;
    (void)xbn_unpack(c, v);
    xb_fpush(c, v);
    done(c, 0, 0);
}

void xb_fldst(XbCpu *c, u32 i)
{
    XbF80 v = *reg(c, i);
    xb_fpush(c, v);
    done(c, 0, 0);
}

void xb_fild(XbCpu *c, s64 v)
{
    xb_fpush(c, xbn_from_int(v));
    done(c, 0, 0);
}

void xb_fldc(XbCpu *c, u32 which)
{
    xb_fpush(c, xbn_const(which, (c->fcw >> 10) & 3u));
    done(c, 0, 0);
}

u32 xb_fst32(XbCpu *c)
{
    XbF80 v = *reg(c, 0);
    u32 fl, up, e = (v.se & 0x7fffu) - 16256u;
    if (e - 1u < 253u && v.sig >> 63) {
        u64 lost = v.sig & 0xffffffffffull;
        u32 q = (u32)(v.sig >> 40), rc = (c->fcw >> 10) & 3u;
        /* Nearest even, with no branch on the value: the tie bit is noise to a predictor. */
        up = rc ? (lost && rc != 3 && (rc == 2) != ((v.se & 0x8000u) != 0))
                : (u32)(lost + (q & 1u) > 0x8000000000ull);
        xb_store_done(c, lost ? XF_PE : 0u, up);
        return ((v.se & 0x8000u) << 16) | (((e - 1u) << 23) + q + up);
    }
    u64 r = xbn_to_ieee(c, v, 24, 8, &fl, &up);
    xb_store_done(c, fl, up);
    return (u32)r;
}

u64 xb_fst64(XbCpu *c)
{
    u32 fl, up;
    u64 r = xbn_to_ieee(c, *reg(c, 0), 53, 11, &fl, &up);
    xb_store_done(c, fl, up);
    return r;
}

XbF80 xb_fst80(XbCpu *c) { XbF80 v = *reg(c, 0); done(c, 0, 0); return v; }

void xb_fstst(XbCpu *c, u32 i) { set(c, i, *reg(c, 0)); done(c, 0, 0); }

u64 xb_fist(XbCpu *c, u32 bits)
{
    u32 fl, up;
    XbF80 v = *reg(c, 0);
    u32 e = (v.se & 0x7fffu) - 16383u;
    /* A normal value of at least one, to nearest even. Overflow takes the general path. */
    if (e < bits - 1u && v.sig >> 63 && !(c->fcw & 0xc00u)) {
        u64 q = v.sig >> (63u - e), lost = v.sig << (e + 1u);
        q += up = (u32)(lost >> 63) & (u32)(((lost << 1) | (q & 1u)) != 0);
        if (!(q >> (bits - 1u))) {
            xb_store_done(c, lost ? XF_PE : 0u, up);
            return ((v.se & 0x8000u) ? 0 - q : q) & (UINT64_MAX >> (64u - bits));
        }
    }
    u64 r = xbn_to_int(c, v, bits, &fl, &up);
    xb_store_done(c, fl, up);
    return r;
}

#if defined(_MSC_VER) && defined(_M_X64)
/* Normal binary32/64 at nearest-even, or extended precision with
 * directed rounding. Keep the low product or alignment limb through
 * normalization. Larger exponent gaps need only a sticky bit. */
static __forceinline int normal_op(XbCpu *c, u32 op, XbF80 *dst, XbF80 b)
{
    u32 pc = c->fcw & 0x300u, rc = (c->fcw >> 10) & 3u;
    u32 sign = dst->se & 0x8000u, ea = dst->se & 0x7fffu, eb = b.se & 0x7fffu;
    u64 x = dst->sig, y = b.sig, unit = rc ? 1 : pc ? 2048ull : 1ull << 40;
    u64 z, lo = 0;
    s32 exp;
    /* A zero term in a transform is exact at any RC if the other
     * operand already fits PC. Preserve both signs of zero. */
    if ((!x || !y) && pc==0x200u && !((x|y)&2047) &&
        (x ? (x>>63 && ea-1u<0x7ffeu) : !ea) && (y ? (y>>63 && eb-1u<0x7ffeu) : !eb) &&
        op<=XB_FSUBR && op!=XB_FDIV) {
        u32 other=b.se&0x8000u;
        if (op==XB_FSUBR) sign^=0x8000u;
        if (op==XB_FSUB) other^=0x8000u;
        if (op==XB_FMUL) { dst->sig=0; dst->se=sign^other; }
        else if (!x && !y) dst->se=sign==other ? sign : rc==1 ? 0x8000u : 0;
        else if (!x) { dst->sig=y; dst->se=other|eb; }
        else dst->se=sign|ea;
        done(c,0,0);
        return 1;
    }
    if ((rc ? pc != 0x300u : pc && pc != 0x200u) || ((x | y) & (unit - 1)) ||
        !((x & y) >> 63) || ea - 1u >= 0x7ffeu || eb - 1u >= 0x7ffeu) return 0;
    if (op == XB_FMUL) {
        lo = _umul128(x, y, &z);
        exp = (s32)(ea + eb) - 16382;
        if (!(z >> 63)) { z = (z << 1) | (lo >> 63); lo <<= 1; exp--; }
        sign ^= b.se & 0x8000u;
    } else {
        if (op != XB_FADD && op != XB_FSUB && op != XB_FSUBR) return 0;
        u32 other = b.se & 0x8000u;
        if (op == XB_FSUBR) sign ^= 0x8000u;
        if (op == XB_FSUB) other ^= 0x8000u;
        if (ea < eb || (ea == eb && x < y)) {
            u64 t = x; x = y; y = t;
            u32 e = ea; ea = eb; eb = e;
            u32 s = sign; sign = other; other = s;
        }
        u32 gap = ea - eb;
        exp = (s32)ea;
        if (gap >= 64) { lo = gap == 64 ? y : 1; y = 0; }
        else if (gap) { lo = y << (64 - gap); y >>= gap; }
        if (sign == other) {
            z = x + y;
            if (z < x) {
                lo = (z << 63) | (lo >> 1) | (lo & 1);
                z = (1ull << 63) | (z >> 1); exp++;
            }
        } else {
            unsigned long top;
            z = x - y - (lo != 0);
            lo = 0 - lo;
            if (!z) return 0; /* exact cancellation or a sub-limb difference */
            if (!(z >> 63)) {
                _BitScanReverse64(&top, z);
                z = (z << (63 - top)) | (lo >> (top + 1));
                lo <<= 63 - top; exp -= (s32)(63 - top);
            }
        }
    }
    if (exp < 1 || exp >= 0x7ffe) return 0;
    u64 lost = (z & (unit - 1)) | (lo != 0);
    u32 up = rc ? (lost && rc != 3 && (rc == 2) != (sign != 0))
                : (lost > unit / 2 || (lost == unit / 2 && (z & unit)));
    z &= ~(unit - 1);
    if (up && !(z += unit)) { z = 1ull << 63; exp++; }
    dst->sig = z;
    dst->se = sign | (u32)exp;
    done(c, lost ? XF_PE : 0u, up);
    return 1;
}
#endif

static void arith(XbCpu *c, u32 op, u32 dst, XbF80 b, u32 den)
{
    XbF80 *target = reg(c, dst);
#if defined(_MSC_VER) && defined(_M_X64)
    if (!den && (ieee_op(c, op, target, b) || normal_op(c, op, target, b))) return;
#endif
    XbF80 a = *target;
    XbRes r;
    if (op == XB_FSUBR) r = xbn_arith(c, XB_FSUB, b, a, den);
    else if (op == XB_FDIVR) r = xbn_arith(c, XB_FDIV, b, a, den);
    else r = xbn_arith(c, op, a, b, den);
    set(c, dst, r.v);
    done(c, r.fl, r.up);
}

void xb_fop_st(XbCpu *c, u32 op, u32 dst, u32 src)
{
    (void)reg(c, dst);
    arith(c, op, dst, *reg(c, src), 0);
}

void xb_fop_m32(XbCpu *c, u32 op, u32 bits)
{
    u32 den;
    XbF80 b = from32(bits, &den);
    arith(c, op, 0, b, den);
}
void xb_fop_m64(XbCpu *c, u32 op, u64 bits)
{
    u32 den;
    XbF80 b = xbn_from_ieee(bits, 53, 11, &den);
    arith(c, op, 0, b, den);
}
void xb_fop_int(XbCpu *c, u32 op, s32 v) { arith(c, op, 0, xbn_from_int(v), 0); }

static u32 compare(XbCpu *c, XbF80 b, u32 den, u32 quiet, int *order)
{
    u32 snan, d;
    *order = xbn_compare(c, *reg(c, 0), b, den, &snan, &d);
    return (d ? XF_DE : 0u) | ((*order == 2 && (snan || !quiet)) ? XF_IE : 0u);
}

static void fcom(XbCpu *c, XbF80 b, u32 den, u32 quiet)
{
    int o;
    u32 fl = compare(c, b, den, quiet, &o);
    done_cc(c, fl, o == 2 ? XF_C3 | XF_C2 | XF_C0 : o == 0 ? XF_C3 : o < 0 ? XF_C0 : 0u);
}
void xb_fcom_st(XbCpu *c, u32 i, u32 quiet)
{
    fcom(c, *reg(c, i), 0, quiet);
}
void xb_fcom_m32(XbCpu *c, u32 bits)
{
    u32 den;
    XbF80 b = from32(bits, &den);
    fcom(c, b, den, 0);
}
void xb_fcom_m64(XbCpu *c, u64 bits)
{
    u32 den;
    XbF80 b = xbn_from_ieee(bits, 53, 11, &den);
    fcom(c, b, den, 0);
}
void xb_fcom_int(XbCpu *c, s32 v) { fcom(c, xbn_from_int(v), 0, 0); }
void xb_ftst(XbCpu *c)
{
    XbF80 z;
    z.sig = 0; z.se = 0;
    fcom(c, z, 0, 0);
}

u32 xb_fcomi(XbCpu *c, u32 i, u32 quiet)
{
    int o;
    u32 fl = compare(c, *reg(c, i), 0, quiet, &o);
    u32 r = o == 2 ? 0x45u : o == 0 ? 0x40u : o < 0 ? 0x01u : 0u;
    if (fl & ~c->fcw) { /* Flags retire even when the pending fault suppresses the pop. */
        c->cf = r & 1; c->pf = (r >> 2) & 1; c->zf = r >> 6; c->of = c->sf = c->af = 0;
    }
    c->fsw |= fl; xb_x87_check(c); /* FCOMI writes integer flags and preserves C1. */
    return r;
}
void xb_fxam(XbCpu *c)
{
    XbF80 v = c->st[c->ftop & 7u];
    u32 ex = v.se & 0x7fffu, cc;
    if ((c->fempty >> (c->ftop & 7u)) & 1u) cc = XF_C3 | XF_C0;
    else if (ex == 0x7fffu && (v.sig >> 63)) cc = (v.sig << 1) == 0 ? XF_C2 | XF_C0 : XF_C0;
    else if (ex == 0) cc = v.sig == 0 ? XF_C3 : XF_C3 | XF_C2;
    else cc = (v.sig >> 63) ? XF_C2 : 0u;
    done_cc(c, 0, cc | ((v.se >> 15) & 1u ? XF_C1 : 0u));
}
void xb_fxch(XbCpu *c, u32 i)
{
    XbF80 a = *reg(c, 0), b = *reg(c, i);
    set(c, 0, b);
    set(c, i, a);
    done(c, 0, 0);
}
void xb_fchs(XbCpu *c) { reg(c, 0)->se ^= 0x8000u; done(c, 0, 0); }
void xb_fabs(XbCpu *c) { reg(c, 0)->se &= 0x7fffu; done(c, 0, 0); }
void xb_fsqrt(XbCpu *c)
{
#if defined(_MSC_VER) && defined(_M_X64)
    XbF80 *a=reg(c,0);
    if (ieee_op(c,XB_SQRT_OP,a,*a)) return;
#endif
    XbRes r = xbn_sqrt(c, *reg(c, 0));
    set(c, 0, r.v);
    done(c, r.fl, r.up);
}
void xb_frndint(XbCpu *c)
{
    XbRes r = xbn_rndint(c, *reg(c, 0));
    set(c, 0, r.v);
    done(c, r.fl, r.up);
}
void xb_fprem(XbCpu *c)
{
    u32 q, defined;
    XbF80 a = *reg(c, 0);
    XbRes r = xbn_prem(c, a, *reg(c, 1), &q, &defined);
    set(c, 0, r.v);
    if (defined) done_cc(c, r.fl, ((q & 4u) ? XF_C0 : 0u) | ((q & 2u) ? XF_C3 : 0u) | ((q & 1u) ? XF_C1 : 0u));
    else done(c, r.fl, 0);
}
void xb_fprem1(XbCpu *c) { set(c, 0, exact_pair(c, *reg(c, 0), *reg(c, 1), 1)); xb_x87_check(c); }
void xb_fscale(XbCpu *c) { set(c, 0, exact_pair(c, *reg(c, 0), *reg(c, 1), 0)); xb_x87_check(c); }
void xb_fxtract(XbCpu *c)
{
    XbF80 v = *reg(c, 0), exponent = {1ull << 63, 0x7fffu};
    XbNum a = xbn_unpack(c, v);
    u32 fl = 0;
    if (a.k == XK_ZERO) { exponent.se = 0xffffu; fl = XF_ZE; }
    else if (a.k >= XK_QNAN) {
        if (a.k == XK_SNAN) fl = XF_IE;
        v.sig |= 1ull << 62;
        exponent = v;
    } else if (a.k == XK_FIN) {
        if (a.den) fl = XF_DE;
        exponent = xbn_from_int(a.e);
        v.se = (a.s << 15) | 16383u;
        v.sig = a.m;
    }
    set(c, 0, exponent);
    xb_fpush(c, v);
    done(c, fl, 0);
}
void xb_fldcw(XbCpu *c, u32 v)
{
    if (((v >> 8) & 3u) == 1u)
        xb_x87_stop(c, "x87 control word holds the reserved precision");
    c->fcw = XB_FCW(v);
    xb_x87_check(c);
}

u32 xb_fnstsw(XbCpu *c) { return (c->fsw | (c->ftop << 11)) & 0xffffu; }
void xb_fnclex(XbCpu *c) { c->fsw &= XF_CC; }
void xb_fninit(XbCpu *c) { c->fcw = 0x37fu; c->fsw = 0; c->fempty = 0xffu; c->ftop = 0; }
void xb_ffree(XbCpu *c, u32 i) { c->fempty |= 1u << ((c->ftop + i) & 7u); }
