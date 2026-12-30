/* The x87's transcendental instructions, fscale, fprem1 and fxtract (x86core/wide.py). A port build (W32_PORT=1) computes
   them in host double precision with the shared file. The judge mocks each one like a callee: no reference has the
   processor's bits, so the code around the instruction is judged and the instruction's own result is not. */
#ifndef W32_PORT
#define XB_MOCK_TRANS
#include "xb_rt.h"

void xb_ftrans(XbCpu *c, u32 which)
{
    switch (which) {
    case 0xF1: case 0xF3: case 0xF9: xb_mock_x87(c, which, 2, -1); break; /* fyl2x fpatan fyl2xp1 */
    case 0xF5: case 0xFD: xb_mock_x87(c, which, 2, 0); break;             /* fprem1 fscale */
    case 0xF2: case 0xF4: case 0xFB: xb_mock_x87(c, which, 1, 1); break;  /* fptan fxtract fsincos */
    default: xb_mock_x87(c, which, 1, 0); break;                          /* f2xm1 fsin fcos */
    }
}
#endif
#include "../../x86_core/runtime/xb_x87_trans.c"
