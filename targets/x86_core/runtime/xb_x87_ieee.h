/* Bounded RN arithmetic for MSVC x64. Nearest existing: xb_x87_num.c
 * rounds the full extended range and handles all exceptional cases.
 * Restrict both exponents to [-50,50]. Even a one-ulp cancellation is
 * normal in the selected format, and all products/quotients fit. */
#ifndef XB_X87_IEEE_H
#define XB_X87_IEEE_H
#include <intrin.h>
#include <string.h>

static double ieee_value(XbF80 v)
{
    u64 bits=((u64)(v.se&0x8000)<<48)|((u64)((v.se&0x7fff)-15360)<<52)|((v.sig<<1)>>12);
    double x;
    memcpy(&x,&bits,8);
    return x;
}

/* Sign of |x*y|-|z|. No rounded product is used for PE or C1. */
static int product_order(XbF80 x,XbF80 y,XbF80 z)
{
    u64 hi,lo=_umul128(x.sig,y.sig,&hi);
    u32 e=(x.se&0x7fff)+(y.se&0x7fff)-16382;
    if (!(hi>>63)) { hi=(hi<<1)|(lo>>63); lo<<=1; --e; }
    if (e!=(z.se&0x7fff)) return e>(z.se&0x7fff) ? 1 : -1;
    return hi==z.sig ? (lo!=0) : hi>z.sig ? 1 : -1;
}

enum { XB_SQRT_OP=6 };
static int ieee_op(XbCpu *c,u32 op,XbF80 *dst,XbF80 b)
{
    XbF80 a=*dst;
    u32 mode=XB_FCW_MODE(c);
    if ((mode!=0x222 && mode!=0x22) || !((a.sig&b.sig)>>63) ||
        ((a.sig|b.sig)&(mode==0x222 ? 2047ull : (1ull<<40)-1)) ||
        (a.se&0x7fff)-16333>100 || (b.se&0x7fff)-16333>100 ||
        (op==XB_SQRT_OP && (a.se&0x8000))) return 0;
    u32 csr=_mm_getcsr();
    if ((csr&0x7f80)!=0x1f80) return 0; /* masked, round to nearest */
    if (op==XB_FSUBR || op==XB_FDIVR) {
        XbF80 t=a; a=b; b=t;
        op=op==XB_FSUBR ? XB_FSUB : XB_FDIV;
    }
    if (op==XB_FSUB) b.se^=0x8000;
    double x=ieee_value(a),y=ieee_value(b),z;
    if (mode==0x222) {
        if (op==XB_SQRT_OP) {
            __m128d m=_mm_set_sd(x);
            z=_mm_cvtsd_f64(_mm_sqrt_sd(m,m));
        } else if (op==XB_FDIV) z=x/y;
        else if (op==XB_FMUL) z=x*y;
        else z=x+y;
    } else {
        /* Round directly to binary32 to avoid double rounding. */
        float f=(float)x,g=(float)y;
        if (op==XB_SQRT_OP) z=_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(f)));
        else if (op==XB_FDIV) z=f/g;
        else if (op==XB_FMUL) z=f*g;
        else z=f+g;
    }
    u64 bits;
    memcpy(&bits,&z,8);
    XbF80 result={(1ull<<63)|(bits<<11),((u32)(bits>>48)&0x8000)|(((u32)(bits>>52)&2047)+15360)};
    int excess;
    if (op==XB_SQRT_OP) excess=product_order(result,result,a);
    else if (op==XB_FDIV) excess=product_order(result,b,a);
    else if (op==XB_FMUL) excess=-product_order(a,b,result);
    else {
        /* FastTwoSum residual with the larger magnitude first. */
        if ((a.se&0x7fff)<(b.se&0x7fff) ||
            ((a.se&0x7fff)==(b.se&0x7fff) && a.sig<b.sig)) {
            double t=x; x=y; y=t;
        }
        double r=y-(z-x);
        excess=(r!=0) ? ((r<0)==(z<0) ? -1 : 1) : 0;
        if (!z) result=(XbF80){0,0};
    }
    _mm_setcsr(csr);
    *dst=result;
    c->fsw=(c->fsw&~XF_C1)|(excess ? XF_PE : 0)|(excess>0 ? XF_C1 : 0);
    return 1;
}
#endif
