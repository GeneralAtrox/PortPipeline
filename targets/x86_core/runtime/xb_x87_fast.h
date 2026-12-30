/* Win32 x64 x87 arithmetic. Host rounding is nearest-even at guest boundaries.
 * Guest status is independent of host sticky bits. Keep the full x87 range
 * via xb_x87.c when either the operands or the answer need more exponent bits. */
#ifndef XB_X87_FAST_H
#define XB_X87_FAST_H
#include <intrin.h>
#include <string.h>

enum { XB_SQRT_OP=6 };

/* Called only at entry and after a host transition, never per operation. */
static __forceinline void xb_host_fp(void)
{
    if (_mm_getcsr()!=0x1f80u) _mm_setcsr(0x1f80u);
}

static __forceinline int xb_fast_term(XbF80 a,u32 limit,u64 mask,double *v)
{
    u32 e=a.se&32767;
    u64 bits=(u64)(a.se&32768)<<48;
    if (a.sig|e) {
        if (!(a.sig>>63) || (a.sig&mask) || e+limit-16383>2*limit) return 0;
        bits|=((u64)(e-15360)<<52)|((a.sig<<1)>>12);
    }
    memcpy(v,&bits,8);
    return 1;
}

/* Compare the exact magnitude of x*y with z, for nonzero normal terms. */
static __forceinline int xb_product_order(XbF80 x,XbF80 y,XbF80 z)
{
    u64 hi,lo=_umul128(x.sig,y.sig,&hi);
    u32 e=(x.se&32767)+(y.se&32767)-16382;
    if (!(hi>>63)) { hi=(hi<<1)|(lo>>63); lo<<=1; --e; }
    if (e!=(z.se&32767)) return e>(z.se&32767) ? 1 : -1;
    return hi==z.sig ? (lo!=0) : hi>z.sig ? 1 : -1;
}

static __forceinline XbF80 xb_fast_result(u64 bits)
{
    XbF80 z={0,(u32)(bits>>48)&32768};
    if (bits<<1) {
        z.sig=(1ull<<63)|(bits<<11);
        z.se|=((u32)(bits>>52)&2047)+15360;
    }
    return z;
}

static __forceinline int xb_fast_op(XbCpu *c,u32 op,XbF80 *dst,XbF80 b,int dead)
{
    u32 mode=XB_FCW_MODE(c);
    if (mode!=0x222 && mode!=0x022 && mode!=0xe22) return 0;
    XbF80 a=*dst;
    if (op==XB_FSUBR || op==XB_FDIVR) {
        XbF80 t=a; a=b; b=t;
        op=op==XB_FSUBR ? XB_FSUB : XB_FDIV;
    }
    if (op==XB_FSUB) b.se^=32768;
    int single=mode==0x022;
    u32 limit=single ? 100 : 900;
    u64 mask=single ? (1ull<<40)-1 : 2047;
    double x,y,z;
    if (!xb_fast_term(a,limit,mask,&x) || !xb_fast_term(b,limit,mask,&y)) return 0;
    if ((op==XB_SQRT_OP && a.sig && (a.se&32768)) || (op==XB_FDIV && !b.sig)) return 0;
    /* Cancellation stays normal. For products and quotients bound the
     * unnormalised exponent too, including a possible carry or borrow. */
    if ((op==XB_FMUL || op==XB_FDIV) && a.sig && b.sig) {
        int e=(int)(a.se&32767)-16383,f=(int)(b.se&32767)-16383;
        int scale=op==XB_FMUL ? e+f : e-f;
        int bound=single ? 125 : 1021;
        if (scale < -bound || scale > bound) return 0;
    }
    if (single) {
        float f=(float)x,g=(float)y;
        if (op==XB_SQRT_OP) z=_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(f)));
        else if (op==XB_FDIV) z=f/g;
        else if (op==XB_FMUL) z=f*g;
        else z=f+g;
    } else {
        if (op==XB_SQRT_OP) {
            __m128d m=_mm_set_sd(x);
            z=_mm_cvtsd_f64(_mm_sqrt_sd(m,m));
        } else if (op==XB_FDIV) z=x/y;
        else if (op==XB_FMUL) z=x*y;
        else z=x+y;
    }
    u64 bits;
    memcpy(&bits,&z,8);
    XbF80 result=xb_fast_result(bits);
    if (!dead || mode==0xe22) {
        int excess=0;
        if (a.sig && b.sig && result.sig) {
            if (op==XB_SQRT_OP) excess=xb_product_order(result,result,a);
            else if (op==XB_FDIV) excess=xb_product_order(result,b,a);
            else if (op==XB_FMUL) excess=-xb_product_order(a,b,result);
            else {
                /* FastTwoSum with larger magnitude first. The residual's
                 * sign suffices even when the result was rounded to 24 bits. */
                if ((a.se&32767)<(b.se&32767) ||
                    ((a.se&32767)==(b.se&32767) && a.sig<b.sig)) {
                    double t=x; x=y; y=t;
                }
                double r=y-(z-x);
                if (r!=0) excess=(r<0)==(z<0) ? -1 : 1;
            }
        }
        if (mode==0xe22 && excess>0) result=xb_fast_result(bits-1);
        c->fsw=(c->fsw&~XF_C1)|(excess ? XF_PE : 0)|(excess>0 && mode!=0xe22 ? XF_C1 : 0);
    }
    *dst=result;
    return 1;
}
#endif
