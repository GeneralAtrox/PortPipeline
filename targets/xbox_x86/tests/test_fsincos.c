/* Link with xb_x87{,_conv,_num,_trans}.c. No guest memory is accessed. */
#include "xb_rt.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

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

static void check(u32 input, u32 cosine, u32 sine, u32 flags)
{
    XbCpu c = {0};
    xb_fninit(&c);
    xb_fld32(&c, input);
    xb_ftrans(&c, 0xfb);
    assert((c.fsw & (XF_IE | XF_C2)) == flags);
    assert(xb_fst32(&c) == cosine);
    xb_fpop(&c);
    if (!(flags & XF_C2)) {
        assert(xb_fst32(&c) == sine);
        xb_fpop(&c);
    }
    assert(c.ftop == 0 && c.fempty == 255u);
}

int main(void)
{
    check(0, 0x3f800000u, 0, 0);
    check(0x7fc12345u, 0x7fc12345u, 0x7fc12345u, 0);
    check(0xff800001u, 0xffc00001u, 0xffc00001u, XF_IE);
    check(0x7f800000u, 0xffc00000u, 0xffc00000u, XF_IE);
    check(0xff800000u, 0xffc00000u, 0xffc00000u, XF_IE);
    check(0x5f000000u, 0x5f000000u, 0, XF_C2);
    puts("FSINCOS passed 6 cases");
    return 0;
}
