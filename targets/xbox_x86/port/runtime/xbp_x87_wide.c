/* Out-of-line inline-x87 paths (declared in xbp_x87_arith.h): precision
 * control 24 with operands beyond binary32, and the binary64 and integer
 * memory forms. Each matches the reference kernel (runtime/xb_x87.c) bit for
 * bit, checked by tests/test_inline_x87.c, and falls back to it. */
#include "xbp_inline_x87.h"
#undef xb_fop_m64
#undef xb_fop_int
#undef xb_fcom_m64
#undef xb_fcom_int
#undef xb_fsqrt

/* A normal binary64 quotient or root rounded once more to 24 bits. Every
 * 24-bit midpoint is a binary64 value, so unless the binary64 result is a
 * midpoint the exact value lies strictly on the same side of every midpoint
 * and both round alike. A midpoint goes to the reference. */
static int xbp_narrow24(double r, XbF80 *q)
{
    u64 bits, tail;
    memcpy(&bits, &r, sizeof bits);
    tail = bits & 0x1fffffffull;
    if (tail == 0x10000000ull) return 0;
    bits = (bits - tail) + (tail > 0x10000000ull ? 0x20000000ull : 0);
    memcpy(&r, &bits, sizeof r);
    *q = xbp_normal(r);
    return 1;
}

/* The reference kernel's integer sum (xb_x87.c, normal_op) for operands with
 * at least 11 trailing zero significand bits, rounded at bit `shift` (40 for
 * PC 24, 11 for PC 53). A shifted-out tail first occurs at exponent gap >= 12,
 * where subtraction renormalizes by at most one place, so the jammed low bit
 * stays below the guard bit. */
static int xbp_add_int(XbCpu *c, u32 op, XbF80 *p, XbF80 b, u32 shift)
{
    u32 sign = p->se & 0x8000u, other = b.se & 0x8000u, ea = p->se & 0x7fffu, eb = b.se & 0x7fffu;
    u64 x = p->sig, y = b.sig, z, unit = 1ull << shift, lost;
    s32 exp;
    if (op == XB_FSUBR) sign ^= 0x8000u;
    if (op == XB_FSUB) other ^= 0x8000u;
    if (ea < eb || (ea == eb && x < y)) {
        u64 t = x; x = y; y = t;
        u32 e = ea; ea = eb; eb = e;
        u32 s = sign; sign = other; other = s;
    }
    u32 gap = ea - eb;
    exp = (s32)ea;
    if (gap >= 64) y = 1;
    else if (gap) y = (y >> gap) | ((y << (64 - gap)) != 0);
    if (sign == other) {
        z = x + y;
        if (z < x) { z = (1ull << 63) | (z >> 1) | (z & 1); exp++; }
    } else {
        unsigned long top;
        z = x - y;
        if (!z) {
            p->se = 0;
            p->sig = 0;
            c->fsw &= ~XF_C1;
            return 1;
        }
#ifdef _M_IX86
        if (_BitScanReverse(&top, (u32)(z >> 32))) top += 32;
        else _BitScanReverse(&top, (u32)z);
#else
        _BitScanReverse64(&top, z);
#endif
        z <<= 63 - top;
        exp -= (s32)(63 - top);
    }
    if (exp < 1 || exp >= 0x7ffe) return 0;
    lost = z & (unit - 1);
    u32 up = lost > unit / 2 || (lost == unit / 2 && (z & unit));
    z -= lost;
    if (up && !(z += unit)) { z = 1ull << 63; exp++; }
    p->sig = z;
    p->se = sign | (u32)exp;
    c->fsw = (c->fsw & ~XF_C1) | (lost ? XF_PE : 0u) | (up ? XF_C1 : 0u);
    return 1;
}

/* Round to nearest at PC 24 or 53, operands of at most 53 significant bits
 * (binary32, binary64 and 32-bit integer loads, and every PC 24/53 result).
 * A nonzero extended exponent with the integer bit clear is not a normal and
 * must go to the full decoder. */
int xbp_arith_wide(XbCpu *c, u32 op, XbF80 *p, XbF80 b)
{
    XbF80 a = *p;
    u32 ea = a.se & 0x7fffu, eb = b.se & 0x7fffu, pc = c->fcw & 0xf00u;
    if ((pc && pc != 0x200u) || ((a.sig | b.sig) & 2047u)) return 0;
    u32 shift = pc ? 11u : 40u;
    if (op == XB_FDIV || op == XB_FDIVR) {
        /* Restrict both operands so the quotient is a normal binary64. */
        if (ea - 15883u > 1000u || eb - 15883u > 1000u || !((a.sig & b.sig) >> 63)) return 0;
        if (op == XB_FDIVR) {
            XbF80 t = a;
            a = b;
            b = t;
        }
        XbF80 q;
        double r = xbp_double(a) / xbp_double(b);
        if (pc) q = xbp_normal(r);
        else if (!xbp_narrow24(r, &q)) return 0;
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
            /* x + 0 is x rounded to the precision: inline only when exact. */
            if (((a.sig | b.sig) & ((1ull << shift) - 1u))) return 0;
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
        if (op != XB_FADD && op != XB_FSUB && op != XB_FSUBR) return 0;
        if (!pc) {
            if (ea - 1u >= 0x7ffeu || eb - 1u >= 0x7ffeu) return 0;
            return xbp_add_int(c, op, p, b, shift);
        }
        if (ea - 15483u > 1800u || eb - 15483u > 1800u) return 0;
        xbp_sum(c, p, a, b, op);
        return 1;
    }
    if (ea - 1u >= 0x7ffeu || eb - 1u >= 0x7ffeu) return 0;
    /* One native wide multiply supplies the exact rounding direction for C1.
     * Even a product of two binary32 inputs can exceed binary32's range. */
    u64 hi, lo = xbp_mul_wide(a.sig, b.sig, &hi), mask = (1ull << shift) - 1u;
    u32 exp = ea + eb - 16382u;
    if (!(hi >> 63)) { hi = (hi << 1) | (lo >> 63); lo <<= 1; exp--; }
    if (exp - 1u >= 0x7ffdu) return 0;
    u64 tail = (hi & mask) | (lo != 0);
    u32 up = (u32)((tail + (mask >> 1) + ((hi >> shift) & 1u)) >> shift);
    hi = (hi & ~mask) + ((u64)up << shift);
    if (!hi) { hi = 1ull << 63; exp++; }
    p->sig = hi;
    p->se = ((a.se ^ b.se) & 0x8000u) | exp;
    c->fsw = (c->fsw & ~XF_C1) | (tail ? XF_PE : 0u) | (up << 9);
    return 1;
}
void xbp_sqrt_wide(XbCpu *c)
{
    XbF80 *p = xbp_st(c, 0), a = *p, q;
    if ((c->fcw & 0xf00u) || a.se - 15361u > 2045u || !(a.sig >> 63) || (a.sig & 2047u) ||
        !xbp_narrow24(sqrt(xbp_double(a)), &q)) {
        xb_fsqrt(c);
        return;
    }
    xbp_residual(c, q, q, a);
    *p = q;
}

void xbp_op_m64(XbCpu *c, u32 op, u64 bits)
{
    XbF80 b;
    if (!xbp_decode64(bits, &b) || !xbp_arithmetic(c, op, xbp_st(c, 0), b)) xb_fop_m64(c, op, bits);
}

void xbp_op_int(XbCpu *c, u32 op, s32 value)
{
    if (!xbp_arithmetic(c, op, xbp_st(c, 0), xbp_from_int(value))) xb_fop_int(c, op, value);
}

void xbp_com_m64(XbCpu *c, u64 bits)
{
    XbF80 b;
    if (!xbp_decode64(bits, &b) || !xbp_compare(c, *xbp_st(c, 0), b)) xb_fcom_m64(c, bits);
}

void xbp_com_int(XbCpu *c, s32 value)
{
    if (!xbp_compare(c, *xbp_st(c, 0), xbp_from_int(value))) xb_fcom_int(c, value);
}
