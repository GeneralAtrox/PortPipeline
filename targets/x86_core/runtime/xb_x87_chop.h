/* Inline arithmetic and stack operations for translated Win32 x64 code. */
#ifndef XB_X87_CHOP_H
#define XB_X87_CHOP_H
#include "xb_x87_inline.h"
#if defined(_MSC_VER) && defined(_M_X64)

#include "xb_x87_fast.h"

/* Registers move as their two fields. A 16-byte copy of a register that
 * was just written in two parts would stall until both have left the store
 * buffer. */
static __forceinline void xb_chop_push(XbCpu *c,u64 sig,u32 se)
{
    u32 k=(c->ftop-1)&7;
    if (!(c->fempty&(1u<<k))) xb_x87_stop(c,"x87 stack overflow");
    c->ftop=k;
    c->st[k].sig=sig;
    c->st[k].se=se;
    c->fempty&=~(1u<<k);
    c->fsw&=~XF_C1;
}

/* Widen a zero or normal value. Others go to the general routines. */
static __forceinline int xb_widen32(u32 bits,u64 *sig,u32 *se)
{
    u32 e=(bits>>23)&255;
    *sig=(1ull<<63)|((u64)bits<<40);
    *se=((bits>>16)&0x8000)|(e+16256);
    if (e-1<254) return 1;
    *sig=0;
    *se=(bits>>16)&0x8000;
    return !(bits<<1);
}

static __forceinline int xb_widen64(u64 bits,u64 *sig,u32 *se)
{
    u32 e=(u32)(bits>>52)&2047;
    *sig=(1ull<<63)|(bits<<11);
    *se=((u32)(bits>>48)&0x8000)|(e+15360);
    if (e-1<2046) return 1;
    *sig=0;
    *se=(u32)(bits>>48)&0x8000;
    return !(bits<<1);
}

static __forceinline void xb_chop_load32(XbCpu *c,u32 bits)
{
    u64 sig;
    u32 se;
    if (xb_widen32(bits,&sig,&se)) xb_chop_push(c,sig,se);
    else xb_load32_inline(c,bits);
}

static __forceinline void xb_chop_load64(XbCpu *c,u64 bits)
{
    u64 sig;
    u32 se;
    if (xb_widen64(bits,&sig,&se)) xb_chop_push(c,sig,se);
    else xb_load64_inline(c,bits);
}

static __forceinline void xb_chop_int(XbCpu *c,s64 x)
{
    u64 m=x<0 ? 0-(u64)x : (u64)x;
    unsigned long top;
    if (_BitScanReverse64(&top,m))
        xb_chop_push(c,m<<(63-top),(x<0 ? 0x8000u : 0u)|((u32)top+16383u));
    else xb_chop_push(c,0,0);
}

static __forceinline void xb_chop_dup(XbCpu *c,u32 i)
{
    const XbF80 *v=xb_slot(c,i);
    xb_chop_push(c,v->sig,v->se);
}

static __forceinline void xb_chop_copy(XbCpu *c,u32 i)
{
    const XbF80 *v=xb_slot(c,0);
    u32 k=(c->ftop+i)&7,se=v->se;
    c->st[k].sig=v->sig;
    c->st[k].se=se;
    c->fempty&=~(1u<<k);
    c->fsw&=~XF_C1;
}

static __forceinline void xb_chop_exchange(XbCpu *c,u32 i)
{
    XbF80 *a=xb_slot(c,0),*b=xb_slot(c,i);
    u64 sig=a->sig;
    u32 se=a->se;
    a->sig=b->sig;
    a->se=b->se;
    b->sig=sig;
    b->se=se;
    c->fsw&=~XF_C1;
}

static __forceinline void xb_chop_sign(XbCpu *c,u32 keep,u32 flip)
{
    XbF80 *v=xb_slot(c,0);
    v->se=(v->se&keep)^flip;
    c->fsw&=~XF_C1;
}

static __forceinline u64 xb_chop_store64(XbCpu *c)
{
    const XbF80 *v=xb_slot(c,0);
    u64 sig=v->sig;
    u32 se=v->se,e=(se&0x7fff)-15360;
    if (!(sig|(se&0x7fff))) {
        c->fsw&=~XF_C1;
        return (u64)se<<48;
    }
    if (e-1>=2046 || !(sig>>63) || (sig&2047)) return xb_store64_inline(c);
    c->fsw&=~XF_C1;
    return ((u64)(se&0x8000)<<48)|((u64)e<<52)|((sig<<1)>>12);
}

/* Compare st(0) with a value, when both are zero or normal. */
static __forceinline int xb_chop_order(XbCpu *c,u64 y,u32 b)
{
    const XbF80 *v=xb_slot(c,0);
    u64 x=v->sig;
    u32 a=v->se,m=a&0x7fff,n=b&0x7fff;
    if ((!(x>>63) || m-1>=0x7ffe) && (x|m)) return 0;
    if ((!(y>>63) || n-1>=0x7ffe) && (y|n)) return 0;
    u32 equal=m==n && x==y && (a==b || !m);
    u32 less=(a^b)&0x8000 ? a>>15 : (a>>15)^(m==n ? x<y : m<n);
    c->fsw=(c->fsw&~XF_CC)|(equal ? XF_C3 : less ? XF_C0 : 0);
    return 1;
}

static __forceinline void xb_chop_compare(XbCpu *c,u32 i,u32 quiet)
{
    const XbF80 *v=xb_slot(c,i);
    if (!xb_chop_order(c,v->sig,v->se)) xb_compare_inline(c,i,quiet);
}

static __forceinline void xb_chop_compare32(XbCpu *c,u32 bits)
{
    u64 sig;
    u32 se;
    if (!xb_widen32(bits,&sig,&se) || !xb_chop_order(c,sig,se)) xb_compare32_inline(c,bits);
}

static __forceinline void xb_chop_compare64(XbCpu *c,u64 bits)
{
    u64 sig;
    u32 se;
    if (!xb_widen64(bits,&sig,&se) || !xb_chop_order(c,sig,se)) xb_fcom_m64(c,bits);
}

static __forceinline u32 xb_chop_status(const XbCpu *c)
{
    return (c->fsw|(c->ftop<<11))&0xffff;
}

#undef xb_fop_st
#undef xb_fop_m32
#undef xb_fop_m64
#undef xb_fld32
#undef xb_fld64
#undef xb_fild
#undef xb_fldst
#undef xb_fstst
#undef xb_fxch
#undef xb_fst64
#undef xb_fcom_st
#undef xb_fcom_m32
#undef xb_fcom_m64
#undef xb_fnstsw
#if defined(xb_fsqrt)
#undef xb_fsqrt
#endif
static __forceinline void xb_fast_st(XbCpu *c,u32 op,u32 dst,u32 src,int dead)
{
    XbF80 *a=xb_slot(c,dst);
    if (!xb_fast_op(c,op,a,*xb_slot(c,src),dead)) xb_fop_st(c,op,dst,src);
}
static __forceinline void xb_fast_sqrt(XbCpu *c,int dead)
{
    XbF80 *a=xb_slot(c,0);
    if (!xb_fast_op(c,XB_SQRT_OP,a,*a,dead)) xb_fsqrt(c);
}
static __forceinline void xb_fast_m32(XbCpu *c,u32 op,u32 bits,int dead)
{
    XbF80 b;
    if (!xb_widen32(bits,&b.sig,&b.se) || !xb_fast_op(c,op,xb_slot(c,0),b,dead))
        xb_fop_m32(c,op,bits);
}
static __forceinline void xb_fast_m64(XbCpu *c,u32 op,u64 bits,int dead)
{
    XbF80 b;
    if (!xb_widen64(bits,&b.sig,&b.se) || !xb_fast_op(c,op,xb_slot(c,0),b,dead))
        xb_fop_m64(c,op,bits);
}
#define xb_fop_st(...) xb_fast_st(__VA_ARGS__,0)
#define xb_fop_m32(...) xb_fast_m32(__VA_ARGS__,0)
#define xb_fop_m64(...) xb_fast_m64(__VA_ARGS__,0)
#define xb_fsqrt(c) xb_fast_sqrt(c,0)
#define xb_fop_st_dead(...) xb_fast_st(__VA_ARGS__,1)
#define xb_fop_m32_dead(...) xb_fast_m32(__VA_ARGS__,1)
#define xb_fop_m64_dead(...) xb_fast_m64(__VA_ARGS__,1)
#define xb_fsqrt_dead(c) xb_fast_sqrt(c,1)
#define xb_fld32 xb_chop_load32
#define xb_fld64 xb_chop_load64
#define xb_fild xb_chop_int
#define xb_fldst xb_chop_dup
#define xb_fstst xb_chop_copy
#define xb_fxch xb_chop_exchange
#define xb_fst64 xb_chop_store64
#define xb_fcom_st xb_chop_compare
#define xb_fcom_m32 xb_chop_compare32
#define xb_fcom_m64 xb_chop_compare64
#define xb_fnstsw xb_chop_status
#define xb_fchs(c) xb_chop_sign(c,~0u,0x8000u)
#define xb_fabs(c) xb_chop_sign(c,0x7fffu,0u)
#endif
#endif
