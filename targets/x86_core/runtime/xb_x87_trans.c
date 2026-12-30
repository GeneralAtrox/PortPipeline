/* The x87 transcendental instructions for port builds (XBX86_PORT=1; decode_x87.py "ftrans"): f2xm1 fyl2x fptan
   fpatan fyl2xp1 fsincos fsin fcos. The judge leaves them untranslated, because the processor's
   results are not correctly rounded and no bit-exact rule is published; a port runs them in host double precision,
   which is within a unit in the last place of the float and double results a title stores, not the processor's bits.
   Our own code. */
#include <math.h>
#include <string.h>
#include "xb_rt.h"

#ifndef XB_MOCK_TRANS
static u32 slot(XbCpu *c, u32 i)
{
    u32 k = (c->ftop + i) & 7u;
    if ((c->fempty >> k) & 1u) xb_x87_stop(c, "x87 stack underflow");
    return k;
}

static double get(XbCpu *c, u32 i)
{
    u32 fl, up;
    u64 b = xbn_to_ieee(c, c->st[slot(c, i)], 53, 11, &fl, &up);
    double d;
    memcpy(&d, &b, 8);
    return d;
}

static XbF80 f80(double d)
{
    u64 b;
    u32 den;
    memcpy(&b, &d, 8);
    return xbn_from_ieee(b, 53, 11, &den);
}

/* A domain error, a pole or an overflow shows as a result that is not finite. */
static void put(XbCpu *c, u32 i, double d)
{
    if ((c->fcw & 63u) != 63u && !isfinite(d)) xb_x87_stop(c, "a transcendental result with an exception unmasked");
    c->st[slot(c, i)] = f80(d);
}

static void cc(XbCpu *c, u32 set, u32 clear) { c->fsw = (c->fsw & ~clear) | set; }

void xb_ftrans(XbCpu *c, u32 which)
{
    if (which == 0xF4) { xb_fxtract(c); return; }
    if ((c->fcw & 0x22u) != 0x22u) xb_x87_stop(c, "a transcendental with denormal or precision unmasked");
    if (which == 0xF5) { xb_fprem1(c); return; }
    if (which == 0xFD) { xb_fscale(c); return; }
    double x = get(c, 0);
    switch (which) {
    case 0xF0: put(c, 0, expm1(x * 0.69314718055994530942)); break;          /* f2xm1 */
    case 0xF1: put(c, 1, get(c, 1) * log2(x)), xb_fpop(c); break;             /* fyl2x */
    case 0xF9: put(c, 1, get(c, 1) * log1p(x) * 1.44269504088896340736), xb_fpop(c); break; /* fyl2xp1 */
    case 0xF3: put(c, 1, atan2(get(c, 1), x)), xb_fpop(c); break;             /* fpatan */
    default:                                                                    /* fptan fsincos fsin fcos */
        /* The range check applies to finite arguments. FSINCOS returns two
           quiet NaNs on NaN or masked infinity, preserving the stack effect
           expected by the two following stores. Keep the extended payload. */
        if (which == 0xFB && (c->st[c->ftop].se & 0x7fffu) == 0x7fffu) {
            XbF80 v = c->st[c->ftop];
            if (!(v.sig & (1ull << 62))) {
                c->fsw |= XF_IE;
                if ((v.sig << 1) == 0) v.se = 0xffffu;
                v.sig |= 1ull << 62;
            }
            cc(c, 0, XF_C2 | XF_C1);
            xb_x87_check(c);
            c->st[c->ftop] = v;
            xb_fpush(c, v);
            break;
        }
        if (!(fabs(x) < 9.2233720368547758e18)) {
            cc(c, XF_C2, 0);                                                    /* out of range: unchanged */
            break;
        }
        cc(c, 0, XF_C2);
        if (which == 0xFE) put(c, 0, sin(x));
        else if (which == 0xFF) put(c, 0, cos(x));
        else if (which == 0xF2) put(c, 0, tan(x)), xb_fpush(c, f80(1.0));
        else if (which == 0xFB) put(c, 0, sin(x)), xb_fpush(c, f80(cos(x)));
        else xb_x87_stop(c, "an x87 instruction ftrans does not know");
        break;
    }
}

#endif

/* The environment holds physical tags, followed by registers in ST order.
   The port does not track last-instruction or last-operand pointers. */
void xb_fnsave(XbCpu *c, u32 addr, u32 bits)
{
    u32 stride = bits == 16u ? 2u : 4u;
    u32 size = 7u * stride;
    u32 tags = 0;
    for (u32 i = 0; i < 8u; ++i) {
        u32 k = (c->ftop + i) & 7u;
        XbF80 st = c->st[k];
        tags |= xb_ftag(c, k) << (2u * k);
        u32 p = addr + size + 10u * i;
        wr32(p, (u32)st.sig);
        wr32(p + 4u, (u32)(st.sig >> 32));
        wr16(p + 8u, st.se);
    }
    for (u32 i = 0; i < size; i += 2u) wr16(addr + i, 0u);
    wr16(addr, c->fcw);
    wr16(addr + stride, xb_fnstsw(c));
    wr16(addr + 2u * stride, tags);
    xb_fninit(c);
}

void xb_frstor(XbCpu *c, u32 addr, u32 bits)
{
    u32 stride = bits == 16u ? 2u : 4u;
    u32 status = rd16(addr + stride);
    u32 tags = rd16(addr + 2u * stride);
    /* With no unmasked exception pending, FRSTOR clears summary and busy. */
    c->fsw = status & ~((7u << 11) | 0x8080u);
    xb_fldcw(c, rd16(addr));
    c->ftop = (status >> 11) & 7u;
    c->fempty = 0;
    for (u32 i = 0; i < 8u; ++i) {
        u32 k = (c->ftop + i) & 7u;
        u32 p = addr + 7u * stride + 10u * i;
        c->st[k].sig = rd32(p) | ((u64)rd32(p + 4u) << 32);
        c->st[k].se = rd16(p + 8u);
        if (((tags >> (2u * k)) & 3u) == 3u) c->fempty |= 1u << k;
    }
}
