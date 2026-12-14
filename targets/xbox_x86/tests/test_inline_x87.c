/* MSVC x64, /O2 /fp:strict /W4 /WX /std:c11 /DXBP_PORT. Include runtime
 * and port/runtime, then link with runtime/xb_x87{,_conv,_num,_trans}.c. */
#include "xbp_inline_x87.h"
#include <stdio.h>
#include <stdlib.h>

/* Keep direct access to the independent extended-precision implementations. */
#undef xb_fld32
#undef xb_fst32
#undef xb_fldst
#undef xb_fstst
#undef xb_fpop
#undef xb_fop_st
#undef xb_fop_m32
#undef xb_fcom_st
#undef xb_fcom_m32
#undef xb_fnstsw
#undef xb_fsqrt
#undef xb_fldc
#undef xb_fst64
#undef xb_fchs
#undef xb_fild

void xb_x87_stop(XbCpu *c, const char *why)
{
    (void)c;
    fprintf(stderr, "%s\n", why);
    abort();
}

u32 rd16(u32 a) { (void)a; abort(); }
u32 rd32(u32 a) { (void)a; abort(); }
void wr16(u32 a, u32 v) { (void)a; (void)v; abort(); }
void wr32(u32 a, u32 v) { (void)a; (void)v; abort(); }

static u32 seed = 0x8128f537u;

static u32 next(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static int equal(const XbCpu *a, const XbCpu *b)
{
    if (a->ftop != b->ftop || a->fsw != b->fsw || a->fempty != b->fempty || a->fcw != b->fcw) return 0;
    for (u32 i = 0; i < 8; i++)
        if (a->st[i].se != b->st[i].se || a->st[i].sig != b->st[i].sig) return 0;
    return 1;
}

static u32 operand(void)
{
    static const u32 special[] = {0, 0x80000000u, 0x7f800000u, 0xff800000u,
                                  0x3f800000u, 0xbf800000u, 1, 0x7fc01234u};
    u32 k = next() & 31;
    return k < 8 ? special[k] : next();
}

int main(void)
{
    for (u32 i = 0; i < 1500000; i++) {
        XbCpu a = {0}, b;
        u32 x = operand(), y = operand(), op = next() % 6;
        /* The reference stops on denormal memory numerator / zero. */
        if (!(i & 1u) && op == XB_FDIVR && !(x << 1) && (y << 1) && (y << 1) < 0x1000000u) op = XB_FDIV;
        a.fempty = 255;
        a.ftop = next() & 7;
        a.fsw = next() & 0x473fu;
        a.fcw = 0x27fu;
        if (i % 4 == 0) {
            u32 rounding = (next() % 4) << 10;
            a.fcw = 0x7fu + rounding + (next() % 3 == 0 ? 0 : next() % 2 ? 512 : 768);
        }
        b = a;
        xb_fld32(&a, x);
        xbp_ld32(&b, x);
        if (i & 1) {
            u32 dst = (i >> 1) & 1;
            xb_fld32(&a, y);
            xbp_ld32(&b, y);
            xb_fop_st(&a, op, dst, dst ^ 1);
            xbp_op_st(&b, op, dst, dst ^ 1);
            if (dst) {
                xb_fpop(&a);
                xbp_pop(&b);
            }
        } else {
            xb_fop_m32(&a, op, y);
            xbp_op_m32(&b, op, y);
        }
        if (!equal(&a, &b)) goto fail;
        XbCpu root = a, fast = b;
        xb_fsqrt(&root);
        xbp_sqrt(&fast);
        if (!equal(&root, &fast) || xb_fst64(&root) != xbp_st64(&fast) || !equal(&root, &fast)) goto fail;
        xb_fldc(&root, i % 7);
        xbp_ldc(&fast, i % 7);
        xb_fchs(&root);
        xbp_chs(&fast);
        if (!equal(&root, &fast)) goto fail;
        xb_fild(&root, (s32)x);
        xbp_ild(&fast, (s32)x);
        if (!equal(&root, &fast)) goto fail;
        u32 z = operand();
        xb_fldst(&a, 0);
        xbp_ldst(&b, 0);
        xb_fop_m32(&a, XB_FMUL, z);
        xbp_op_m32(&b, XB_FMUL, z);
        if (!equal(&a, &b)) goto fail;
        if (xb_fst32(&a) != xbp_st32(&b) || !equal(&a, &b)) goto fail;
        xb_fcom_st(&a, 1, i & 1);
        xbp_com_st(&b, 1, i & 1);
        if (!equal(&a, &b)) goto fail;
        z = seed & 0x7f7fffffu;
        if (z < 0x800000u) z = 0;
        xb_fcom_m32(&a, z);
        xbp_com_m32(&b, z);
        if (!equal(&a, &b) || xb_fnstsw(&a) != xbp_status(&b)) goto fail;
        xb_fstst(&a, 1);
        xbp_stst(&b, 1);
        xb_fpop(&a);
        xbp_pop(&b);
        if (equal(&a, &b)) continue;
fail:
        printf("Mismatch vector %u %08x %08x op %u cw %x fsw %x %x\n", i, x, y, op, a.fcw, a.fsw, b.fsw);
        return 1;
    }
    puts("1500000 x87 differential vectors matched registers, tags, stores and status.");
    return 0;
}
