/* Short FLD / FCOMP and FLD / arithmetic / FSTP sequences. Both consume
 * the new stack slot immediately but its physical image remains observable. */
#ifndef XBP_X87_PAIR_H
#define XBP_X87_PAIR_H
#include "xbp_x87_block.h"
#include "xbp_inline_x87.h"

static __forceinline int xbp_pair_words(const XbCpu *c, u32 x, u32 addr, u32 *y)
{
    if (!(c->fempty & (1u << ((c->ftop - 1u) & 7u))) || !xbp_block_span(addr, 4u)) return 0;
    *y = xbp_block_read(addr);
    u32 a = x & 0x7fffffffu, b = *y & 0x7fffffffu;
    return (!a || a - 0x800000u < 0x7f000000u) && (!b || b - 0x800000u < 0x7f000000u);
}

static __forceinline void xbp_load_compare(XbCpu *c, u32 x, u32 addr)
{
    u32 y;
    if (xbp_pair_words(c, x, addr, &y)) {
        float a, b;
        memcpy(&a, &x, 4);
        memcpy(&b, &y, 4);
        xbp_decode32(x, &c->st[(c->ftop - 1u) & 7u]);
        c->fsw = (c->fsw & ~XF_CC) | (a == b ? XF_C3 : a < b ? XF_C0 : 0u);
        return;
    }
    xb_fld32(c, x);
    xb_fcom_m32(c, rd32(addr));
    xb_fpop(c);
}

static __forceinline void xbp_binary_store(XbCpu *c, u32 x, u32 op, u32 addr, u32 dst)
{
    u32 y;
    if ((c->fcw & 0xf00u) == 0x200u && (c->fsw & XF_PE) && xbp_block_span(dst, 4u) &&
        xbp_pair_words(c, x, addr, &y) && (op != XB_FDIV || (y << 1))) {
        float a, b;
        memcpy(&a, &x, 4);
        memcpy(&b, &y, 4);
        double z = op == XB_FADD ? (double)a + b : op == XB_FSUB ? (double)a - b :
                   op == XB_FMUL ? (double)a * b : (double)a / b;
        u32 bad = 0, word = xbp_block_store(z, &bad);
        if (!bad) {
            c->st[(c->ftop - 1u) & 7u] = xbp_block_ext(z);
            c->fsw = (c->fsw & ~XF_C1) | (fabs((float)z) > fabs(z) ? XF_C1 : 0u);
            xbp_block_write(dst, word);
            return;
        }
    }
    xb_fld32(c, x);
    xb_fop_m32(c, op, rd32(addr));
    wr32(dst, xb_fst32(c));
    xb_fpop(c);
}
#endif
