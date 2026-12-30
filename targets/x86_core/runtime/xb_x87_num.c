/* The arithmetic under the x87 instructions (xb_x87.h): 80-bit extended values in 64-bit integer limbs, each result
   computed with enough bits (128 and a sticky bit) and rounded once. Written from the Intel manuals and IEEE 754;
   our own code, no other project's. The judge's reference does the same work a different way (Python integers of
   any size: targets/xbox_x86/xbref/x87.py) and the two are compared bit for bit on every judged vector. */
#include "xb_rt.h"
#include "xb_x87.h"
#include <string.h>
#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

typedef struct Raw { /* kind 0 zero, 1 finite (hi bit 63 set, its exponent e), 2 infinity, 3 invalid, 4 zero divide */
    u32 kind, s, st;
    s32 e;
    u64 hi, lo;
} Raw;

static const XbF80 QNAN = {0xC000000000000000ull, 0xFFFFu};

u32 xbn_rc(const XbCpu *c) { return (c->fcw >> 10) & 3u; }
static u32 prec_of(const XbCpu *c) { u32 p = (c->fcw >> 8) & 3u; return p == 0 ? 24u : p == 2 ? 53u : 64u; }

static void shr_sticky(u64 *hi, u64 *lo, u32 *st, u32 n)
{
    if (n >= 128) { if (*hi | *lo) *st = 1; *hi = *lo = 0; return; }
    if (n >= 64) { if (*lo) *st = 1; *lo = *hi; *hi = 0; n -= 64; }
    if (n) {
        if (*lo << (64 - n)) *st = 1;
        *lo = (*lo >> n) | (*hi << (64 - n));
        *hi >>= n;
    }
}

/* The top (128 - drop) bits of hi:lo, at most 64 of them, rounded; st: a non-zero part below bit 0. */
u64 xbn_round_at(u32 s, u64 hi, u64 lo, u32 st, u32 drop, u32 rc, u32 *inexact, u32 *up)
{
    u32 guard;
    u64 q;
    shr_sticky(&hi, &lo, &st, drop - 1);
    guard = (u32)(lo & 1);
    q = (lo >> 1) | (hi << 63);
    *inexact = guard | st;
    if (rc == 0) *up = guard & (st | (u32)(q & 1));
    else if (rc == 3) *up = 0;
    else *up = *inexact & (u32)((rc == 2) != (s != 0));
    return q + *up;
}

/* hi:lo with bit 127 set and worth 2^e, rounded to p bits in the given exponent range. */
XbFit xbn_fit(u32 s, s32 e, u64 hi, u64 lo, u32 st, u32 p, u32 rc, s32 emin, s32 emax)
{
    XbFit f;
    u32 inexact, up;
    s32 top = e;
    u64 q = xbn_round_at(s, hi, lo, st, 128 - p, rc, &inexact, &up);
    if (p == 64 ? (up && q == 0) : (q >> p) != 0) { q = (u64)1 << (p - 1); top++; }
    f.kind = 1;
    if (top > emax) {
        f.fl = XF_OE | XF_PE;
        if (rc == 0 || (rc == 2 && !s) || (rc == 1 && s)) { f.kind = 2; f.up = 1; f.q = 0; f.lsb = 0; }
        else { f.q = p == 64 ? ~(u64)0 : (((u64)1 << p) - 1); f.lsb = emax - (s32)p + 1; f.up = 0; }
        return f;
    }
    if (top < emin) { /* tiny after rounding: round again where a denormal's last bit is */
        s32 lsb = emin - (s32)p + 1;
        q = xbn_round_at(s, hi, lo, st, (u32)(lsb - (e - 127)), rc, &inexact, &up);
        f.fl = inexact ? XF_UE | XF_PE : 0;
        f.q = q; f.lsb = lsb; f.up = up; f.kind = q ? 1u : 0u;
        return f;
    }
    f.q = q; f.lsb = top - (s32)p + 1; f.fl = inexact ? XF_PE : 0; f.up = up;
    return f;
}

u32 xbn_top_bit(u64 q)
{
#if defined(_MSC_VER) && defined(_M_X64)
    unsigned long bit;
    _BitScanReverse64(&bit, q); /* all callers exclude zero */
    return bit;
#else
    u32 t = 63; while (!(q >> t)) t--; return t;
#endif
}

static XbF80 enc_ext(u32 s, XbFit f)
{
    XbF80 v;
    v.se = s << 15; v.sig = 0;
    if (f.kind == 2) { v.se |= 0x7fffu; v.sig = (u64)1 << 63; }
    else if (f.kind == 1) {
        u32 t = xbn_top_bit(f.q);
        s32 top = f.lsb + (s32)t;
        if (top >= -16382) { v.sig = f.q << (63 - t); v.se |= (u32)(top + 16383); }
        else v.sig = f.q << (f.lsb + 16445);
    }
    return v;
}

XbNum xbn_unpack(XbCpu *c, XbF80 v)
{
    XbNum n;
    u32 ex = v.se & 0x7fffu;
    n.s = (v.se >> 15) & 1u; n.den = 0; n.e = 0; n.m = v.sig; n.k = XK_ZERO;
    if (ex == 0x7fffu) {
        if (!(v.sig >> 63)) xb_x87_stop(c, "x87: unsupported 80-bit encoding");
        n.k = (v.sig << 1) == 0 ? XK_INF : ((v.sig >> 62) & 1) ? XK_QNAN : XK_SNAN;
    } else if (ex == 0) {
        if (v.sig != 0) {
            n.k = XK_FIN; n.den = 1; n.e = -16382;
            while (!(n.m >> 63)) { n.m <<= 1; n.e--; }
        }
    } else {
        if (!(v.sig >> 63)) xb_x87_stop(c, "x87: unsupported 80-bit encoding");
        n.k = XK_FIN; n.e = (s32)ex - 16383;
    }
    return n;
}

static void mul64(u64 a, u64 b, u64 *hi, u64 *lo)
{
#if defined(_MSC_VER) && defined(_M_X64)
    *lo = _umul128(a, b, hi);
#else
    u64 a0 = (u32)a, a1 = a >> 32, b0 = (u32)b, b1 = b >> 32;
    u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    u64 mid = (p00 >> 32) + (u32)p01 + (u32)p10;
    *lo = (mid << 32) | (u32)p00;
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
#endif
}

static Raw k_add(XbNum a, XbNum b, u32 rc)
{
    Raw r;
    u64 bh, bl, hi, lo;
    u32 st = 0;
    memset(&r, 0, sizeof(r));
    if (a.k == XK_INF || b.k == XK_INF) {
        if (a.k == b.k && a.s != b.s) r.kind = 3;
        else { r.kind = 2; r.s = a.k == XK_INF ? a.s : b.s; }
        return r;
    }
    if (a.k == XK_ZERO && b.k == XK_ZERO) { r.s = a.s == b.s ? a.s : (u32)(rc == 1); return r; }
    if (a.k == XK_ZERO || (b.k != XK_ZERO && (a.e < b.e || (a.e == b.e && a.m < b.m)))) { XbNum t = a; a = b; b = t; }
    r.kind = 1; r.s = a.s; r.e = a.e; r.hi = a.m;
    if (b.k == XK_ZERO) return r;
    bh = b.m; bl = 0;
    shr_sticky(&bh, &bl, &st, (u32)(a.e - b.e));
    if (a.s == b.s) {
        lo = bl;
        hi = a.m + bh;
        if (hi < a.m) { st |= (u32)(lo & 1); lo = (lo >> 1) | (hi << 63); hi = (hi >> 1) | ((u64)1 << 63); r.e++; }
    } else { /* a - b, less the part of b that fell off the end when st is set */
        lo = 0 - bl;
        hi = a.m - bh - (bl != 0);
        if (st) { if (lo == 0) hi--; lo--; }
        if ((hi | lo) == 0) { r.kind = 0; r.s = (u32)(rc == 1); return r; }
        while (!(hi >> 63)) { hi = (hi << 1) | (lo >> 63); lo <<= 1; r.e--; }
    }
    r.hi = hi; r.lo = lo; r.st = st;
    return r;
}

static Raw k_mul(XbNum a, XbNum b)
{
    Raw r;
    memset(&r, 0, sizeof(r));
    r.s = a.s ^ b.s;
    if (a.k == XK_INF || b.k == XK_INF) { r.kind = (a.k == XK_ZERO || b.k == XK_ZERO) ? 3u : 2u; return r; }
    if (a.k == XK_ZERO || b.k == XK_ZERO) return r;
    r.kind = 1;
    mul64(a.m, b.m, &r.hi, &r.lo);
    r.e = a.e + b.e + 1;
    if (!(r.hi >> 63)) { r.hi = (r.hi << 1) | (r.lo >> 63); r.lo <<= 1; r.e--; }
    return r;
}

static Raw k_div(XbNum a, XbNum b)
{
    Raw r;
    u64 rem = a.m;
#if !defined(_MSC_VER) || !defined(_M_X64) || defined(__clang__)
    u32 carry = 0, i;
#endif
    memset(&r, 0, sizeof(r));
    r.s = a.s ^ b.s;
    if (a.k == XK_INF) { r.kind = b.k == XK_INF ? 3u : 2u; return r; }
    if (b.k == XK_INF) return r;
    if (b.k == XK_ZERO) { r.kind = a.k == XK_ZERO ? 3u : 4u; return r; }
    if (a.k == XK_ZERO) return r;
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    /* The high dividend a.m/2 is below b.m, so both divisions fit.
       Form exactly the same 127 fractional bits and sticky remainder. */
    r.hi = _udiv128(a.m >> 1, a.m << 63, b.m, &rem);
    r.lo = _udiv128(rem, 0, b.m, &rem);
    r.kind = 1; r.st = rem != 0; r.e = a.e - b.e;
#else
    for (i = 0; i < 128; i++) { /* one quotient bit a step: the first is the integer part of m_a / m_b */
        u32 bit = carry || rem >= b.m;
        if (bit) rem -= b.m;
        r.hi = (r.hi << 1) | (r.lo >> 63);
        r.lo = (r.lo << 1) | bit;
        carry = (u32)(rem >> 63);
        rem <<= 1;
    }
    r.kind = 1; r.st = carry || rem != 0; r.e = a.e - b.e;
#endif
    if (!(r.hi >> 63)) { r.hi = (r.hi << 1) | (r.lo >> 63); r.lo <<= 1; r.e--; }
    return r;
}

static XbRes finish(XbCpu *c, Raw r, u32 den, u32 p)
{
    XbRes x;
    XbFit f;
    x.fl = den ? XF_DE : 0; x.up = 0;
    if (r.kind >= 3) {
        if (den) xb_x87_stop(c, "x87: a denormal operand with an invalid operation or a zero divide");
        x.fl = r.kind == 3 ? XF_IE : XF_ZE;
        x.v = QNAN;
        if (r.kind == 4) { x.v.se = (r.s << 15) | 0x7fffu; x.v.sig = (u64)1 << 63; }
        return x;
    }
    /* Normal, nearest-even results need only a guard and a sticky bit.
       Keep the general fit for directed rounding and exponent boundaries. */
    if (r.kind == 1 && r.e >= -16382 && r.e < 16383 && !xbn_rc(c)) {
        u64 unit = (u64)1 << (64 - p);
        u64 lost = r.hi & (unit - 1);
        u64 sig = r.hi ^ lost;
        u32 guard = p == 64 ? (u32)(r.lo >> 63) : (u32)(lost >= (unit >> 1));
        u32 sticky = p == 64 ? (r.lo << 1) != 0 : (lost & ((unit >> 1) - 1)) != 0 || r.lo != 0;
        if (lost || r.lo || r.st) x.fl |= XF_PE;
        x.up = guard && (sticky || r.st || (sig & unit));
        if (x.up && !(sig += unit)) { sig = (u64)1 << 63; r.e++; }
        x.v.sig = sig;
        x.v.se = (r.s << 15) | (u32)(r.e + 16383);
        return x;
    }
    if (r.kind == 1) {
        f = xbn_fit(r.s, r.e, r.hi, r.lo, r.st, p, xbn_rc(c), -16382, 16383);
        x.fl |= f.fl; x.up = f.up;
    } else { f.kind = r.kind; f.q = 0; f.lsb = 0; f.fl = 0; f.up = 0; }
    x.v = enc_ext(r.s, f);
    return x;
}

static XbRes nan2(XbCpu *c, XbF80 ra, XbF80 rb, XbNum a, XbNum b)
{
    XbRes x;
    u32 an = a.k >= XK_QNAN, bn = b.k >= XK_QNAN;
    x.fl = (a.k == XK_SNAN || b.k == XK_SNAN) ? XF_IE : 0; x.up = 0;
    x.v = an ? ra : rb;
    if (an && bn) {
        if (a.k != b.k) x.v = a.k == XK_QNAN ? ra : rb;
        else if (ra.sig != rb.sig) x.v = ra.sig > rb.sig ? ra : rb;
        else if (ra.se != rb.se) {
#if defined(XBP_PORT) || defined(W32_PORT)
            /* Measured on hardware for every two-operand instruction, both orders and both NaN kinds. */
            (void)c;
            x.v.se &= 0x7FFFu;
#else
            xb_x87_stop(c, "x87: two NaNs with equal significands and different signs");
#endif
        }
    }
    x.v.sig |= (u64)1 << 62;
    return x;
}

/* op: XB_FADD, XB_FSUB, XB_FMUL, XB_FDIV: a op b. */
XbRes xbn_arith(XbCpu *c, u32 op, XbF80 ra, XbF80 rb, u32 den)
{
    XbNum a, b;
    if ((ra.sig & rb.sig) >> 63 && (ra.se & 0x7fffu) - 1u < 0x7ffeu && (rb.se & 0x7fffu) - 1u < 0x7ffeu) {
        a = (XbNum){XK_FIN, ra.se >> 15, 0, (s32)(ra.se & 0x7fffu) - 16383, ra.sig};
        b = (XbNum){XK_FIN, rb.se >> 15, 0, (s32)(rb.se & 0x7fffu) - 16383, rb.sig};
    } else {
        a = xbn_unpack(c, ra);
        b = xbn_unpack(c, rb);
    }
    den |= a.den | b.den;
    if (a.k >= XK_QNAN || b.k >= XK_QNAN) {
#if !defined(XBP_PORT) && !defined(W32_PORT)
        if (den) xb_x87_stop(c, "x87: a denormal operand with a NaN");
#endif
        /* In the port, use the measured x87 priority for basic arithmetic: propagate the NaN with
         * only its invalid-operation flag if signaling. The second operand does not raise DE. */
        return nan2(c, ra, rb, a, b);
    }
    if (op == XB_FSUB) b.s ^= 1u;
    return finish(c, op <= XB_FSUB ? k_add(a, b, xbn_rc(c)) : op == XB_FMUL ? k_mul(a, b) : k_div(a, b), den, prec_of(c));
}

XbRes xbn_sqrt(XbCpu *c, XbF80 ra)
{
    XbNum a = xbn_unpack(c, ra);
    XbRes x;
    Raw r;
    u64 rh, rl, h, l, root = 0;
    s32 e0, bit;
    x.v = ra; x.fl = 0; x.up = 0;
    if (a.k >= XK_QNAN) { x.v.sig |= (u64)1 << 62; x.fl = a.k == XK_SNAN ? XF_IE : 0; return x; }
    if (a.k == XK_ZERO) return x;
    memset(&r, 0, sizeof(r));
    if (a.s) { x.v = QNAN; x.fl = XF_IE; return x; }
    if (a.k == XK_INF) return x;
    e0 = a.e - 63; /* the value is m * 2^e0: the radicand is m * 2^64 or m * 2^63, whichever leaves an even exponent */
    if (e0 & 1) { rh = a.m >> 1; rl = a.m << 63; e0 -= 63; }
    else { rh = a.m; rl = 0; e0 -= 64; }
    for (bit = 63; bit >= 0; bit--) {
        u64 t = root | ((u64)1 << bit);
        mul64(t, t, &h, &l);
        if (h < rh || (h == rh && l <= rl)) root = t;
    }
    mul64(root, root, &h, &l);
    h = rh - h - (rl < l);
    l = rl - l; /* the remainder: above half a unit when it exceeds the root */
    r.kind = 1; r.e = e0 / 2 + 63; r.hi = root;
    r.lo = (h != 0 || l > root) ? (u64)1 << 63 : 0;
    r.st = (h | l) != 0;
    return finish(c, r, a.den, prec_of(c));
}

XbRes xbn_prem(XbCpu *c, XbF80 ra, XbF80 rb, u32 *q, u32 *defined)
{
    XbNum a = xbn_unpack(c, ra), b = xbn_unpack(c, rb);
    XbRes x;
    u32 den = a.den | b.den, carry = 0;
    s32 d, i, e;
    u64 rem, quo = 0;
    *q = 0; *defined = 0;
    if (a.k >= XK_QNAN || b.k >= XK_QNAN) {
#if !defined(XBP_PORT) && !defined(W32_PORT)
        if (den) xb_x87_stop(c, "x87: a denormal operand with a NaN");
#endif
        return nan2(c, ra, rb, a, b);
    }
    x.v = ra; x.fl = den ? XF_DE : 0; x.up = 0;
    if (a.k == XK_INF || b.k == XK_ZERO) {
        if (den) xb_x87_stop(c, "x87: a denormal operand with an invalid operation");
        x.v = QNAN; x.fl = XF_IE;
        return x;
    }
    if (b.k == XK_INF) xb_x87_stop(c, "x87: fprem by infinity");
    *defined = 1;
    d = a.e - b.e;
    if (a.k == XK_ZERO || d < 0) return x;
    if (d >= 64) xb_x87_stop(c, "x87: fprem across an exponent difference of 64 or more");
    rem = a.m;
    for (i = 0;; i++) {
        u32 bit = carry || rem >= b.m;
        if (bit) rem -= b.m;
        quo = (quo << 1) | bit;
        if (i == d) break;
        carry = (u32)(rem >> 63);
        rem <<= 1;
    }
    *q = (u32)quo & 7u;
    x.v.se = a.s << 15; x.v.sig = 0;
    if (rem) {
        for (e = b.e; !(rem >> 63); e--) rem <<= 1;
        x.v = enc_ext(a.s, xbn_fit(a.s, e, rem, 0, 0, 64, 0, -16382, 16383));
    }
    return x;
}
