/* x87 floating point of translated original-Xbox code, exact: docs/XBOX_X86_TARGET.md, "x87".
   The eight registers hold the 80-bit extended format as bits (XbF80 in XbCpu) and every operation is done in
   integer arithmetic or, on x64, bounded IEEE operations with exact residual checks. Both round once under
   the selected 24-bit, 53-bit or 64-bit precision and rounding mode. The stack is a real
   stack (ftop, an empty bit per physical register). Written from the Intel manuals; our own code.
   What stops loudly instead of being approximated (xb_x87_stop does not return): a stack fault, an unmasked exception,
   a control word holding the reserved precision, an unsupported 80-bit encoding, and the few cases the
   manuals leave open (two NaNs differing only in sign, a denormal operand with a NaN or an invalid operation,
   fprem by infinity or across an exponent difference of 64 or more). */
#ifndef XB_X87_H
#define XB_X87_H

#define XF_IE 0x01u
#define XF_DE 0x02u
#define XF_ZE 0x04u
#define XF_OE 0x08u
#define XF_UE 0x10u
#define XF_PE 0x20u
#define XF_PENDING 0x8080u /* exception summary and busy */
#define XF_C0 0x100u
#define XF_C1 0x200u
#define XF_C2 0x400u
#define XF_C3 0x4000u
#define XF_CC (XF_C0 | XF_C1 | XF_C2 | XF_C3)

enum { XB_FADD, XB_FSUB, XB_FMUL, XB_FDIV, XB_FSUBR, XB_FDIVR };

#define XB_RD64(p) (((u64)rd32((p) + 4u) << 32) | rd32(p))

#ifdef _MSC_VER
__declspec(noreturn)
#else
__attribute__((noreturn))
#endif
void xb_x87_stop(XbCpu *c, const char *why);

void xb_fpush(XbCpu *c, XbF80 v);
void xb_fpop(XbCpu *c);
void xb_fld32(XbCpu *c, u32 bits);
void xb_fld64(XbCpu *c, u64 bits);
void xb_fld80(XbCpu *c, u64 sig, u32 se);
void xb_fldst(XbCpu *c, u32 i);
void xb_fild(XbCpu *c, s64 v);
void xb_fldc(XbCpu *c, u32 which); /* 0 fld1, 1 fldl2t, 2 fldl2e, 3 fldpi, 4 fldlg2, 5 fldln2, 6 fldz */
u32 xb_fst32(XbCpu *c);
u64 xb_fst64(XbCpu *c);
XbF80 xb_fst80(XbCpu *c);
void xb_fstst(XbCpu *c, u32 i);
u64 xb_fist(XbCpu *c, u32 bits);
/* st(dst) = st(dst) op operand; the R forms: operand op st(dst). */
void xb_fop_st(XbCpu *c, u32 op, u32 dst, u32 src);
void xb_fop_m32(XbCpu *c, u32 op, u32 bits);
void xb_fop_m64(XbCpu *c, u32 op, u64 bits);
void xb_fop_int(XbCpu *c, u32 op, s32 v);
void xb_fcom_st(XbCpu *c, u32 i, u32 quiet);
void xb_fcom_m32(XbCpu *c, u32 bits);
void xb_fcom_m64(XbCpu *c, u64 bits);
void xb_fcom_int(XbCpu *c, s32 v);
u32 xb_fcomi(XbCpu *c, u32 i, u32 quiet); /* ZF in bit 6, PF in bit 2, CF in bit 0 */
void xb_ftst(XbCpu *c);
void xb_fxam(XbCpu *c);
void xb_fxch(XbCpu *c, u32 i);
void xb_fchs(XbCpu *c);
void xb_fabs(XbCpu *c);
void xb_fsqrt(XbCpu *c);
void xb_frndint(XbCpu *c);
void xb_fprem(XbCpu *c);
void xb_fprem1(XbCpu *c);
void xb_fscale(XbCpu *c);
void xb_fxtract(XbCpu *c);
/* What an x87 keeps of a control word: bit 6 always reads as 1, and bits 7 and 13 to 15 as 0 (measured on two Intel
 * processors: 023F reads back as 027F, FFFF as 1F7F). Programs compare the stored word: the C run-time library's sin and
 * cos return at once only for exactly 027F. Everything that sets fcw from outside goes through this. */
#define XB_FCW(v) (((v) & 0x1f3fu) | 0x40u)
void xb_fldcw(XbCpu *c, u32 v);
/* Precision, rounding and the two masks needed for fast arithmetic. The fast paths compare this: none of them can raise one
 * of the other four exceptions, so they stay valid while a program has those unmasked. */
#define XB_FCW_MODE(c) ((c)->fcw & 0xf22u)
/* No handler runs: an exception the program unmasked stops loudly at the instruction that raises it. A tiny result
 * that is exact sets no UE here, although a processor with UE unmasked reports it. */
static inline void xb_x87_check(XbCpu *c)
{
    if (c->fsw & ~c->fcw & 63u) { c->fsw |= XF_PENDING; xb_x87_stop(c, "unmasked x87 exception"); }
}
u32 xb_fnstsw(XbCpu *c);
void xb_fnclex(XbCpu *c);
void xb_fninit(XbCpu *c);
/* In the header because the Win32 judge substitutes its own trans.c. */
static inline u32 xb_ftag(const XbCpu *c, u32 k)
{
    if (c->fempty & (1u << k)) return 3u;
    XbF80 v = c->st[k];
    u32 e = v.se & 0x7fffu;
    if (!e && !v.sig) return 1u;
    return e && e != 0x7fffu && (v.sig >> 63) ? 0u : 2u;
}

static inline void xb_fnstenv(XbCpu *c, u32 p)
{
    u32 tags = 0;
    for (u32 k = 0; k < 8u; ++k) tags |= xb_ftag(c, k) << (k * 2u);
    wr32(p, 0xffff0000u | c->fcw);
    wr32(p + 4u, 0xffff0000u | xb_fnstsw(c));
    wr32(p + 8u, 0xffff0000u | tags);
    /* As in FNSAVE, last IP, opcode and operand addresses are unavailable. */
    wr32(p + 12u, 0);
    wr32(p + 16u, 0);
    wr32(p + 20u, 0);
    wr32(p + 24u, 0xffff0000u);
    c->fcw |= 63u;
    c->fsw &= ~0x8080u;
}

static inline void xb_fldenv(XbCpu *c, u32 p)
{
    u32 cw = XB_FCW(rd16(p)), sw = rd16(p + 4u), tags = rd16(p + 8u);
    (void)rd32(p + 12u);
    (void)rd32(p + 16u);
    (void)rd32(p + 20u);
    (void)rd32(p + 24u);
    c->fcw = cw;
    c->ftop = (sw >> 11) & 7u;
    c->fsw = (sw & ~0xb880u) | ((sw & ~cw & 63u) ? 0x8080u : 0u);
    c->fempty = 0;
    for (u32 k = 0; k < 8u; ++k)
        if (((tags >> (2u * k)) & 3u) == 3u) c->fempty |= 1u << k;
}

static inline void xb_fisttp(XbCpu *c, u32 p, u32 bits)
{
    u32 cw = c->fcw;
    c->fcw |= 0xc00u;
    u64 v = xb_fist(c, bits);
    c->fcw = cw;
    if (bits == 16u) wr16(p, (u32)v & 65535u);
    else wr32(p, (u32)v);
    if (bits == 64u) wr32(p + 4u, (u32)(v >> 32));
    xb_fpop(c);
}

void xb_fnsave(XbCpu *c, u32 addr, u32 bits);
void xb_frstor(XbCpu *c, u32 addr, u32 bits);
void xb_ffree(XbCpu *c, u32 i);
/* Port builds only (xb_x87_trans.c): the transcendental instruction whose D9 byte is which, in host double. */
void xb_ftrans(XbCpu *c, u32 which);

/* A precision exception on a memory store is reported after writing
   the rounded result and popping. Invalid, overflow and underflow
   suppress the write and the pop. */
static inline void xb_store_done(XbCpu *c, u32 fl, u32 up)
{
    u32 fault = fl & ~c->fcw & 63u;
    if (fault & (XF_OE | XF_UE)) { fl &= ~XF_PE; up = 0; }
    c->fsw = (c->fsw & ~XF_C1) | fl | (up ? XF_C1 : 0u);
    if (fault) {
        c->fsw |= XF_PENDING;
        if (fault & ~XF_PE) xb_x87_stop(c, "unmasked x87 store exception");
    }
}

static inline void xb_fwait(XbCpu *c)
{
    if (c->fsw & 0x80u) xb_x87_stop(c, "pending x87 exception");
}

/* The arithmetic under the instructions (xb_x87_num.c). */
enum { XK_ZERO, XK_FIN, XK_INF, XK_QNAN, XK_SNAN };
typedef struct XbNum { /* finite: m has bit 63 set and the value is m * 2^(e - 63) */
    u32 k, s, den;
    s32 e;
    u64 m;
} XbNum;
typedef struct XbRes {
    XbF80 v;
    u32 fl, up;
} XbRes;

typedef struct XbFit { /* a rounded result: kind 0 zero, 1 q * 2^lsb, 2 infinity */
    u32 kind, fl, up;
    s32 lsb;
    u64 q;
} XbFit;

u32 xbn_rc(const XbCpu *c);
u32 xbn_top_bit(u64 q);
u64 xbn_round_at(u32 s, u64 hi, u64 lo, u32 st, u32 drop, u32 rc, u32 *inexact, u32 *up);
XbFit xbn_fit(u32 s, s32 e, u64 hi, u64 lo, u32 st, u32 p, u32 rc, s32 emin, s32 emax);
XbNum xbn_unpack(XbCpu *c, XbF80 v);
XbF80 xbn_from_ieee(u64 u, u32 p, u32 eb, u32 *den);
XbF80 xbn_from_int(s64 v);
XbRes xbn_arith(XbCpu *c, u32 op, XbF80 a, XbF80 b, u32 den);
XbRes xbn_sqrt(XbCpu *c, XbF80 a);
XbRes xbn_rndint(XbCpu *c, XbF80 a);
XbRes xbn_prem(XbCpu *c, XbF80 a, XbF80 b, u32 *q, u32 *defined);
u64 xbn_to_ieee(XbCpu *c, XbF80 v, u32 p, u32 eb, u32 *fl, u32 *up);
u64 xbn_to_int(XbCpu *c, XbF80 v, u32 bits, u32 *fl, u32 *up);
int xbn_compare(XbCpu *c, XbF80 a, XbF80 b, u32 den, u32 *snan, u32 *den_out); /* -1, 0, 1, or 2 unordered */
XbF80 xbn_const(u32 which, u32 rc);

/* Helpers used only by xb_x87.c. These instructions ignore the precision control. */
#ifdef XB_X87_EXACT
static XbF80 scaled_value(XbCpu *c, u32 sign, u64 m, s32 e)
{
    XbFit f = xbn_fit(sign, e, m, 0, 0, 64, xbn_rc(c), -16382, 16383);
    XbF80 v = {f.q, sign << 15};
    if (f.kind == 2) { v.sig = 1ull << 63; v.se |= 0x7fffu; }
    else if (f.q >> 63) v.se |= (u32)(f.lsb + 16446);
    c->fsw |= f.fl | (f.up ? XF_C1 : 0u);
    return v;
}

static XbF80 scale_by(XbCpu *c, XbNum a, XbNum b)
{
    XbF80 v = {0, a.s << 15};
    if (b.k == XK_INF) {
        if (!b.s) { v.sig = 1ull << 63; v.se |= 0x7fffu; }
        return v;
    }
    if (a.k != XK_FIN) return c->st[c->ftop];
    s32 n = b.e < 0 ? 0 : b.e >= 16 ? 65536 : (s32)(b.m >> (63 - b.e));
    return scaled_value(c, a.s, a.m, a.e + (b.s ? -n : n));
}

static XbF80 nearest_rem(XbCpu *c, XbNum a, XbNum b)
{
    s32 d = a.e - b.e;
    u64 r = a.m;
    u32 q = 0;
    c->fsw &= ~XF_CC;
    if (a.k == XK_ZERO) return c->st[c->ftop];
    if (b.k == XK_INF || d < -1) return scaled_value(c, a.s, r, a.e);
    /* Intel partial reduction takes 32 + D mod 32 bits and truncates. */
    if (d >= 64) {
        c->fsw |= XF_C2;
        d = 32 + (d & 31);
        b.e = a.e - d;
    }
    if (d == -1) {
        if (r <= b.m) return scaled_value(c, a.s, r, a.e);
        r = b.m - (r - b.m);
        --b.e;
        q = 1;
        a.s ^= 1u;
    } else {
        /* Long division. Carry is the 65th bit of the doubled remainder. */
        u32 carry = 0;
        for (;;) {
            u32 bit = carry || r >= b.m;
            q = (q << 1) | bit;
            if (bit) r -= b.m;
            if (!d--) break;
            carry = (u32)(r >> 63);
            r <<= 1;
        }
        if (!(c->fsw & XF_C2) && (r > b.m - r || (r == b.m - r && (q & 1)))) {
            r = b.m - r;
            ++q;
            a.s ^= 1u;
        }
    }
    if (!(c->fsw & XF_C2))
        c->fsw |= ((q & 4u) << 6) | ((q & 2u) << 13) | ((q & 1u) << 9);
    if (!r) { XbF80 zero = {0, a.s << 15}; return zero; }
    u32 shift = 63 - xbn_top_bit(r);
    return scaled_value(c, a.s, r << shift, b.e - (s32)shift);
}

static XbF80 exact_pair(XbCpu *c, XbF80 x, XbF80 y, int remainder_op)
{
    XbNum a = xbn_unpack(c, x), b = xbn_unpack(c, y);
    c->fsw &= ~(XF_C1 | (remainder_op ? XF_C2 : 0u));
    if (a.k >= XK_QNAN || b.k >= XK_QNAN) {
        if (a.k == XK_SNAN || b.k == XK_SNAN) c->fsw |= XF_IE;
        if (a.k < XK_QNAN || (b.k >= XK_QNAN && (y.sig > x.sig || (y.sig == x.sig && y.se < x.se)))) x = y;
        x.sig |= 1ull << 62;
        return x;
    }
    if (remainder_op ? (a.k == XK_INF || b.k == XK_ZERO)
                     : (b.k == XK_INF && a.k == (u32)(b.s ? XK_INF : XK_ZERO))) {
        XbF80 invalid = {0xc000000000000000ull, 0xffffu};
        c->fsw |= XF_IE;
        return invalid;
    }
    if (a.den || b.den) c->fsw |= XF_DE;
    return remainder_op ? nearest_rem(c, a, b) : scale_by(c, a, b);
}
#endif

#endif
