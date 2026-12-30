/* A straight run of x87 code on host doubles. Nearest existing:
 * xb_x87_chop.h, which goes through the 80-bit registers on every step.
 *
 * At 53 bits and round to nearest an x87 result is the binary64 result, as
 * long as neither operand nor result leaves the normal range. The generator
 * (win32_x86/port/tools/w32_double.py) bounds each exponent, tests what it
 * cannot bound, and leaves the run before the instruction whose operand does
 * not fit. PE is sticky and must already be set on entry, so only C1 of the
 * last instruction still depends on the rounding error. */
#ifndef XB_X87_DOUBLE_H
#define XB_X87_DOUBLE_H
#include "xb_rt.h"
#include <math.h>
#include <string.h>

/* Bit i of full is st(i). Bit 8-n of empty is the nth register to push. */
static __forceinline int xb_d_ready(const XbCpu *c,u32 full,u32 empty)
{
    u32 tags=((c->fempty&255)*257u)>>(c->ftop&7);
    return (XB_FCW_MODE(c)==0x222) & ((c->fsw>>5)&1) & ((tags&(full|empty))==empty);
}

static __forceinline double xb_d_from(u64 bits) { double v; memcpy(&v,&bits,8); return v; }
static __forceinline u64 xb_d_bits(double v) { u64 bits; memcpy(&bits,&v,8); return bits; }
static __forceinline double xb_d_from32(u32 bits) { float v; memcpy(&v,&bits,4); return v; }
static __forceinline u32 xb_d_bits32(float v) { u32 bits; memcpy(&bits,&v,4); return bits; }

/* Zero, or 53 bits with an exponent in [-200,200]. */
static __forceinline int xb_d_take(const XbCpu *c,u32 i,double *v)
{
    const XbF80 *r=c->st+((c->ftop+i)&7);
    u64 sig=r->sig;
    u32 se=r->se,e=(se&0x7fff)-15360;
    *v=xb_d_from(((u64)(se&0x8000)<<48)|(sig ? ((u64)e<<52)|((sig<<1)>>12) : 0));
    return (sig>>63 && !(sig&2047) && e-823<=400) || !(sig|(se&0x7fff));
}

static __forceinline int xb_d_near(double v)
{
    u64 bits=xb_d_bits(v);
    return ((u32)(bits>>52)&2047)-823<=400 || !(bits<<1);
}
static __forceinline int xb_d_ok64(u64 bits) { return xb_d_near(xb_d_from(bits)); }
/* Zero or normal binary32. */
static __forceinline int xb_d_ok32(u32 bits)
{
    return (bits<<1)-0x01000000u<0xfe000000u || !(bits<<1);
}
/* v rounded to f without leaving the normal range. */
static __forceinline int xb_d_fits32(double v,float f)
{
    return (xb_d_bits32(f)<<1)-0x02000000u<0xfd000000u || v==0;
}

/* C1: did rounding move the result z away from zero? */
static __forceinline u32 xb_d_up_add(double a,double b,double z)
{
    double t=z-a,e=(a-(z-t))+(b-t);
    return e!=0 && (e<0)!=(z<0) ? XF_C1 : 0;
}
static __forceinline u32 xb_d_up_mul(double a,double b,double z)
{
    double e=fma(a,b,-z);
    return e!=0 && (e<0)!=(z<0) ? XF_C1 : 0;
}
static __forceinline u32 xb_d_up_div(double a,double b,double z)
{
    double e=fma(z,b,-a);
    return e!=0 && (e<0)==(a<0) ? XF_C1 : 0;
}
static __forceinline u32 xb_d_up_sqrt(double a,double z) { return fma(z,z,-a)>0 ? XF_C1 : 0; }
static __forceinline u32 xb_d_up_32(double v,float f) { return fabs((double)f)>fabs(v) ? XF_C1 : 0; }

static __forceinline u32 xb_d_order(double a,double b)
{
    return a<b ? XF_C0 : a==b ? XF_C3 : 0;
}

/* Leave: store the changed registers, then move the top by t. The run used
 * the n registers from lo, and those below the new top are empty. */
static __forceinline void xb_d_put(XbCpu *c,s32 i,double v)
{
    XbF80 *r=c->st+((c->ftop+(u32)i)&7);
    u64 bits=xb_d_bits(v);
    u32 sign=(u32)(bits>>48)&0x8000;
    r->sig=bits<<1 ? (1ull<<63)|(bits<<11) : 0;
    r->se=bits<<1 ? sign|(((u32)(bits>>52)&2047)+15360) : sign;
}
static __forceinline void xb_d_top(XbCpu *c,s32 t,s32 lo,u32 n)
{
    u32 at=(c->ftop+(u32)lo)&7,all=((1u<<n)-1)<<at,none=((1u<<(t-lo))-1)<<at;
    c->fempty=((c->fempty&~(all|(all>>8)))|none|(none>>8))&255;
    c->ftop=(c->ftop+(u32)t)&7;
}
static __forceinline void xb_d_flags(XbCpu *c,u32 mask,u32 value) { c->fsw=(c->fsw&~mask)|value; }

/* The same out of line for the rare early exits. where holds one nibble per
 * value: its register plus 8. shape is t+8, lo+8 and n, a nibble each. */
#if defined(__clang__)
#define XB_COLD __attribute__((cold,noinline,unused)) static
#else
#define XB_COLD __declspec(noinline) static
#endif
XB_COLD void xb_d_leave(XbCpu *c,u32 shape,u32 where,u32 mask,u32 value,const double *v)
{
    for (;where;where>>=4) xb_d_put(c,(s32)(where&15)-8,*v++);
    xb_d_flags(c,mask,value);
    xb_d_top(c,(s32)(shape&15)-8,(s32)((shape>>4)&15)-8,shape>>8);
}
#endif
