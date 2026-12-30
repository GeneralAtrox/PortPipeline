/* Opt-in fast paths for translated MSVC x64 units. Keep the architectural
 * register file canonical across calls, faults, callbacks and snapshots.
 * Nearest existing: xb_x87.c owns the public ABI and general operations. */
#ifndef XB_X87_INLINE_H
#define XB_X87_INLINE_H
#include "xb_rt.h"
#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>

static __forceinline XbF80 *xb_slot(XbCpu *c,u32 i)
{
    u32 k=(c->ftop+i)&7;
    if (c->fempty&(1u<<k)) xb_x87_stop(c,"x87 stack underflow");
    return c->st+k;
}

static __forceinline void xb_push_inline(XbCpu *c,XbF80 v)
{
    u32 k=(c->ftop-1)&7;
    if (!(c->fempty&(1u<<k))) xb_x87_stop(c,"x87 stack overflow");
    c->ftop=k;
    c->st[k]=v;
    c->fempty&=~(1u<<k);
}

static __forceinline void xb_pop_inline(XbCpu *c)
{
    (void)xb_slot(c,0);
    c->fempty|=1u<<c->ftop;
    c->ftop=(c->ftop+1)&7;
}

static __forceinline void xb_exchange_inline(XbCpu *c,u32 i)
{
    XbF80 *a=xb_slot(c,0),*b=xb_slot(c,i),v=*a;
    *a=*b;
    *b=v;
    c->fsw&=~XF_C1;
}

static __forceinline void xb_dup_inline(XbCpu *c,u32 i)
{
    xb_push_inline(c,*xb_slot(c,i));
    c->fsw&=~XF_C1;
}

static __forceinline int xb_single(u32 bits,XbF80 *v)
{
    u32 e=(bits>>23)&255;
    if (e-1>=254) {
        if (bits<<1) return 0;
        v->sig=0; v->se=bits>>16;
    } else {
        v->sig=(1ull<<63)|((u64)bits<<40);
        v->se=((bits>>16)&0x8000)|(e+16256);
    }
    return 1;
}

static __forceinline void xb_load32_inline(XbCpu *c,u32 bits)
{
    XbF80 v;
    if (!xb_single(bits,&v)) { xb_fld32(c,bits); return; }
    xb_push_inline(c,v);
    c->fsw&=~XF_C1;
}

static __forceinline void xb_load64_inline(XbCpu *c,u64 bits)
{
    u32 e=(u32)(bits>>52)&2047;
    if (e-1>=2046) { xb_fld64(c,bits); return; }
    XbF80 v={(1ull<<63)|(bits<<11),((u32)(bits>>48)&0x8000)|(e+15360)};
    xb_push_inline(c,v);
    c->fsw&=~XF_C1;
}

/* Stores round the extended register directly to the destination width.
 * PC affects arithmetic, never this conversion. Leave unmasked exceptions,
 * subnormal/overflow boundaries and noncanonical encodings to the engine. */
static __forceinline u32 xb_store_up(u32 cw,u32 se,u64 lost,u32 nearest)
{
    u32 rc=(cw>>10)&3;
    return rc ? (u32)(lost!=0) & (u32)(rc==2-(se>>15)) : nearest;
}

static __forceinline void xb_store_status(XbCpu *c,u64 lost,u32 up)
{
    c->fsw=(c->fsw&~XF_C1)|((u32)(lost!=0)*XF_PE)|(up*XF_C1);
}

static __forceinline u32 xb_store32_inline(XbCpu *c)
{
    const XbF80 *v=xb_slot(c,0);
    u64 sig=v->sig;
    u32 se=v->se,e=(se&0x7fff)-16256;
    if ((c->fcw&63)!=63) return xb_fst32(c);
    if (e-1>=253 || !(sig>>63)) {
        if (sig || (se&0x7fff)) return xb_fst32(c);
        c->fsw&=~XF_C1;
        return se<<16;
    }
    u64 lost=sig&0xffffffffffull;
    u32 q=(u32)(sig>>40);
    u32 up=xb_store_up(c->fcw,se,lost,(u32)(lost+(q&1)>0x8000000000ull));
    xb_store_status(c,lost,up);
    return ((se&0x8000)<<16)|(((e-1)<<23)+q+up);
}

static __forceinline u64 xb_store64_inline(XbCpu *c)
{
    XbF80 v=*xb_slot(c,0);
    u32 e=(v.se&0x7fff)-15360;
    if (e-1>=2046 || !(v.sig>>63) || (v.sig&2047)) return xb_fst64(c);
    c->fsw&=~XF_C1;
    return ((u64)(v.se&0x8000)<<48)|((u64)e<<52)|((v.sig<<1)>>12);
}

static __forceinline u64 xb_int_inline(XbCpu *c,u32 bits)
{
    const XbF80 *v=xb_slot(c,0);
    u64 sig=v->sig;
    u32 se=v->se,e=(se&0x7fff)-16383;
    if ((c->fcw&63)!=63) return xb_fist(c,bits);
    if (e>=bits-1 || !(sig>>63)) {
        if (sig || (se&0x7fff)) return xb_fist(c,bits);
        c->fsw&=~XF_C1;
        return 0;
    }
    u64 q=sig>>(63-e),lost=sig<<(e+1);
    u32 nearest=(u32)(lost>>63)&(u32)(((lost<<1)|(q&1))!=0);
    u32 up=xb_store_up(c->fcw,se,lost,nearest);
    q+=up;
    if (q>>(bits-1)) return xb_fist(c,bits);
    xb_store_status(c,lost,up);
    return ((se&0x8000) ? 0-q : q)&(UINT64_MAX>>(64-bits));
}

static __forceinline void xb_load_int_inline(XbCpu *c,s64 x)
{
    if ((c->fcw&63)!=63) { xb_fild(c,x); return; }
    u64 m=x<0 ? 0-(u64)x : (u64)x;
    unsigned long top;
    XbF80 v={0};
    if (_BitScanReverse64(&top,m)) {
        v.sig=m<<(63-top);
        v.se=(x<0 ? 0x8000u : 0u)|((u32)top+16383u);
    }
    xb_push_inline(c,v);
    c->fsw&=~XF_C1;
}

static __forceinline int xb_regular(XbF80 v)
{
    return ((v.se&0x7fff)-1<0x7ffe && v.sig>>63) || (!(v.se&0x7fff) && !v.sig);
}

static __forceinline int xb_order_inline(XbCpu *c,XbF80 a,XbF80 b)
{
    if (!xb_regular(a) || !xb_regular(b)) return 0;
    u32 x=a.se&0x7fff,y=b.se&0x7fff;
    u32 equal=(x==y && a.sig==b.sig && (a.se==b.se || !x));
    u32 less=(a.se^b.se)&0x8000 ? a.se>>15 :
        (a.se>>15)^(x==y ? a.sig<b.sig : x<y);
    c->fsw=(c->fsw&~XF_CC)|(equal ? XF_C3 : less ? XF_C0 : 0);
    return 1;
}

static __forceinline void xb_compare_inline(XbCpu *c,u32 i,u32 quiet)
{
    XbF80 a=*xb_slot(c,0),b=*xb_slot(c,i);
    if (!xb_order_inline(c,a,b)) xb_fcom_st(c,i,quiet);
}

static __forceinline void xb_compare32_inline(XbCpu *c,u32 bits)
{
    XbF80 b;
    if (!xb_single(bits,&b) || !xb_order_inline(c,*xb_slot(c,0),b)) xb_fcom_m32(c,bits);
}

/* Truncation to 53 bits. Keep one sticky bit below the low 11 bits.
 * When cancellation can shift more than one bit the exponents differ
 * by at most one, so the aligned low limb is then exactly zero. */
static __forceinline int xb_chop53(XbCpu *c,u32 op,XbF80 *a,XbF80 b)
{
    u64 x=a->sig,y=b.sig,z,lost;
    u32 ea=a->se&0x7fff,eb=b.se&0x7fff,sign=a->se&0x8000;
    if (XB_FCW_MODE(c)!=0xe22 || ((x|y)&2047) || !((x&y)>>63) ||
        ea-1>=0x7ffe || eb-1>=0x7ffe) return 0;
    if (op==XB_FMUL) {
        lost=_umul128(x,y,&z);
        ea=ea+eb-16382;
        if (!(z>>63)) { z=(z<<1)|(lost>>63); --ea; lost<<=1; }
        sign^=b.se&0x8000;
    } else if (op==XB_FDIV || op==XB_FDIVR) {
#if defined(__clang__)
        return 0; /* clang-cl does not provide _udiv128. */
#else
        if (op==XB_FDIVR) {
            u64 t=x; x=y; y=t;
            u32 e=ea; ea=eb; eb=e;
        }
        ea=ea-eb+16383;
        if (x<y) { z=_udiv128(x,0,y,&lost); --ea; }
        else z=_udiv128(x>>1,x<<63,y,&lost);
#endif
        sign^=b.se&0x8000;
    } else {
        u32 other=b.se&0x8000;
        if (op==XB_FSUBR) sign^=0x8000;
        if (op==XB_FSUB) other^=0x8000;
        if (ea<eb || (ea==eb && x<y)) {
            u64 t=x; x=y; y=t;
            u32 e=ea; ea=eb; eb=e;
            u32 s=sign; sign=other; other=s;
        }
        u32 gap=ea-eb;
        if (gap>=64) { lost=1; y=0; }
        else { lost=gap ? y<<(64-gap) : 0; y>>=gap; }
        if (sign==other) {
            z=x+y;
            if (z<x) { lost|=z&1; z=(1ull<<63)|(z>>1); ++ea; }
        } else {
            z=x-y-(lost!=0);
            if (!z) { a->sig=0; a->se=0; c->fsw&=~XF_C1; return 1; }
            if (!(z>>63)) {
                unsigned long top;
                _BitScanReverse64(&top,z);
                z<<=63-top;
                ea-=63-top;
            }
        }
    }
    if (ea-1>=0x7ffe) return 0;
    a->sig=z&~2047ull; a->se=sign|ea;
    c->fsw=(c->fsw&~XF_C1)|((lost || (z&2047)) ? XF_PE : 0);
    return 1;
}

static inline void xb_op_inline(XbCpu *c,u32 op,u32 dst,u32 src)
{
    XbF80 *a=xb_slot(c,dst),b=*xb_slot(c,src);
    if (!xb_chop53(c,op,a,b)) xb_fop_st(c,op,dst,src);
}

static inline void xb_op32_inline(XbCpu *c,u32 op,u32 bits)
{
    XbF80 b;
    if (!xb_single(bits,&b) || !xb_chop53(c,op,xb_slot(c,0),b)) xb_fop_m32(c,op,bits);
}

#define xb_fpush xb_push_inline
#define xb_fpop xb_pop_inline
#define xb_fxch xb_exchange_inline
#define xb_fldst xb_dup_inline
#define xb_fild xb_load_int_inline
#define xb_fld32 xb_load32_inline
#define xb_fld64 xb_load64_inline
#define xb_fst32 xb_store32_inline
#define xb_fst64 xb_store64_inline
#define xb_fist xb_int_inline
#define xb_fcom_st xb_compare_inline
#define xb_fcom_m32 xb_compare32_inline
#define xb_fop_st xb_op_inline
#define xb_fop_m32 xb_op32_inline
#endif
#endif
