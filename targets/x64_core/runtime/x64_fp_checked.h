/* Only the unmasked path needs a fault boundary per instruction. Synthesizing
   #XM from masked sticky bits misses exact tiny results and reports exceptions
   from lanes that never complete. Keep memory access and writeback outside SEH.
   clang-cl needs a real call in the protected scope, even with /fp:strict. */
#ifndef X64_FP_CHECKED_H
#define X64_FP_CHECKED_H
#include <excpt.h>
/* Keep Windows SDK names out of translated units. AMD64 ABI offsets for
   EXCEPTION_POINTERS.ContextRecord and CONTEXT.MxCsr are SDK-checked by
   fp_hardware.c. No application memory is accessed by the filter. */
enum { XFP_CONTEXT=8, XFP_MXCSR=52 };
static inline int xfp_filter(u32 code,const void *info,u32 *guest)
{
    const u8 *context;
    if(code<0xc000008du || code>0xc0000093u || code==0xc0000092u)
        return EXCEPTION_CONTINUE_SEARCH;
    memcpy(&context,(const u8 *)info+XFP_CONTEXT,sizeof context);
    memcpy(guest,context+XFP_MXCSR,sizeof *guest);
    return EXCEPTION_EXECUTE_HANDLER;
}

#define XFP_MASKED(mx) (((mx)&0x1f80u)==0x1f80u)
#define XFP(mx,fn,...) XFP_EVAL(mx,fn,__VA_ARGS__)
#define XFP_EVAL(mx,fn,...) (XFP_MASKED(mx)?observed_##fn(fn(__VA_ARGS__)):checked_##fn(&(mx),__VA_ARGS__))

/* Keep the SEH frame scalar. With a dynamically realigned YMM stack,
   clang-cl 19's filter can recover the saved guest pointer at a wrong offset. */
static __declspec(noinline) inline void xfp_eval(u32 *guest,void (*fn)(void *),void *values)
{
    u32 old=_mm_getcsr();
    __try {
        _mm_setcsr(*guest);
        fn(values);
        *guest=_mm_getcsr();
    } __except(xfp_filter(GetExceptionCode(),_exception_info(),guest)) {
        _mm_setcsr(old);
        abort();
    }
    _mm_setcsr(old);
}

/* MSVC 14.44 /O2 /fp:strict can eliminate an arithmetic instruction when
   only its sticky bits survive. Retain the value even across a full overwrite.
   Clang's empty register input requires no spill. */
#ifdef __clang__
#define XFP_OBSERVE(t,v) __asm__ volatile("" : : "x"(v))
#else
#define XFP_OBSERVE(t,v) volatile t sink=(v); (void)sizeof sink
#endif
#define XFP_FUNC(fn,out,fields,params,args,body) \
    static __forceinline out observed_##fn(out v) { XFP_OBSERVE(out,v); return v; } \
    typedef struct { XFP_ARGS fields out *result; } params_##fn; \
    static inline void raw_##fn(void *data) { params_##fn *p=(params_##fn *)data; body } \
    static inline out checked_##fn(u32 *guest,XFP_ARGS params) { \
        out result; params_##fn values; values.result=&result; XFP_ARGS args \
        xfp_eval(guest,raw_##fn,&values); return result; \
    }
#define XFP_ARGS(...) __VA_ARGS__
#define XFP_ONE(f,t,a) XFP_FUNC(f,t,(a *x;),(a x),(values.x=&x;),*p->result=f(*p->x);)
#define XFP_TWO(f,t,a,b) XFP_FUNC(f,t,(a *x; b *y;),(a x,b y),(values.x=&x; values.y=&y;),*p->result=f(*p->x,*p->y);)
#define XFP_THREE(f,t) XFP_FUNC(f,t,(t *x,*y,*z;),(t x,t y,t z),(values.x=&x; values.y=&y; values.z=&z;),*p->result=f(*p->x,*p->y,*p->z);)

/* Immediate operands remain literal in the actual intrinsic. The slow path
   dispatches once per operation, independent of how many guest sites use it. */
#define XFP_CASE(f,args,i) case i: *p->result=XFP_CALL(f,XFP_ARGS args,i); break;
#define XFP_CALL(f,...) f(__VA_ARGS__)
#define XFP_FOUR(f,a,i) XFP_CASE(f,a,i) XFP_CASE(f,a,i+1) XFP_CASE(f,a,i+2) XFP_CASE(f,a,i+3)
#define XFP_16(f,a,i) XFP_FOUR(f,a,i) XFP_FOUR(f,a,i+4) XFP_FOUR(f,a,i+8) XFP_FOUR(f,a,i+12)
#define XFP_32(f,a,i) XFP_16(f,a,i) XFP_16(f,a,i+16)
#define XFP_64(f,a,i) XFP_32(f,a,i) XFP_32(f,a,i+32)
#define XFP_256(f,a,i) XFP_64(f,a,i) XFP_64(f,a,i+64) XFP_64(f,a,i+128) XFP_64(f,a,i+192)
#define XFP_8(f,a,i) XFP_FOUR(f,a,i) XFP_FOUR(f,a,i+4)
#define XFP_IMM1(f,t,a,count) XFP_FUNC(f,t,(a *x; int *i;),(a x,int i),(values.x=&x; values.i=&i;), \
    switch(*p->i){count(f,(*p->x),0) default:abort();})
#define XFP_IMM2(f,t,count) XFP_FUNC(f,t,(t *x,*y; int *i;),(t x,t y,int i),(values.x=&x; values.y=&y; values.i=&i;), \
    switch(*p->i){count(f,(*p->x,*p->y),0) default:abort();})

#define XFP_BASE(p,s,t) \
    XFP_TWO(p##_add_##s,t,t,t) XFP_TWO(p##_sub_##s,t,t,t) \
    XFP_TWO(p##_mul_##s,t,t,t) XFP_TWO(p##_div_##s,t,t,t) \
    XFP_TWO(p##_min_##s,t,t,t) XFP_TWO(p##_max_##s,t,t,t) \
    XFP_THREE(p##_fmadd_##s,t) XFP_THREE(p##_fmsub_##s,t) \
    XFP_THREE(p##_fnmadd_##s,t) XFP_THREE(p##_fnmsub_##s,t) \
    XFP_IMM2(p##_cmp_##s,t,XFP_32)
#define XFP_PACK(p,s,t) \
    XFP_BASE(p,s,t) XFP_ONE(p##_sqrt_##s,t,t) XFP_IMM1(p##_round_##s,t,t,XFP_16) \
    XFP_TWO(p##_hadd_##s,t,t,t) XFP_TWO(p##_hsub_##s,t,t,t) XFP_TWO(p##_addsub_##s,t,t,t) \
    XFP_THREE(p##_fmaddsub_##s,t) XFP_THREE(p##_fmsubadd_##s,t)
XFP_PACK(_mm,ps,__m128)
XFP_PACK(_mm,pd,__m128d)
XFP_PACK(_mm256,ps,__m256)
XFP_PACK(_mm256,pd,__m256d)
XFP_BASE(_mm,ss,__m128)
XFP_BASE(_mm,sd,__m128d)
XFP_ONE(_mm_sqrt_ss,__m128,__m128)
XFP_TWO(_mm_sqrt_sd,__m128d,__m128d,__m128d)
XFP_IMM2(_mm_round_ss,__m128,XFP_16)
XFP_IMM2(_mm_round_sd,__m128d,XFP_16)
XFP_IMM2(_mm_dp_ps,__m128,XFP_256)
XFP_IMM2(_mm_dp_pd,__m128d,XFP_256)
XFP_IMM2(_mm256_dp_ps,__m256,XFP_256)

#define XFP_SSE(s,t) XFP_TWO(xsse_add_##s,t,t,t) XFP_TWO(xsse_mul_##s,t,t,t)
XFP_SSE(ps,__m128)
XFP_SSE(pd,__m128d)
XFP_SSE(ss,__m128)
XFP_SSE(sd,__m128d)
#define XFP_SCALAR(s,t) \
    XFP_TWO(xsse_comi##s,u32,t,t) XFP_TWO(xsse_ucomi##s,u32,t,t) \
    XFP_ONE(_mm_cvt##s##_si32,s32,t) XFP_ONE(_mm_cvt##s##_si64,s64,t) \
    XFP_ONE(_mm_cvtt##s##_si32,s32,t) XFP_ONE(_mm_cvtt##s##_si64,s64,t) \
    XFP_TWO(_mm_cvtsi32_##s,t,t,s32) XFP_TWO(_mm_cvtsi64_##s,t,t,s64)
XFP_SCALAR(ss,__m128)
XFP_SCALAR(sd,__m128d)
XFP_TWO(_mm_cvtss_sd,__m128d,__m128d,__m128)
XFP_TWO(_mm_cvtsd_ss,__m128,__m128,__m128d)
#define XFP_CONVERT(p,ps,pd,pi) \
    XFP_ONE(p##_cvtepi32_ps,ps,pi) XFP_ONE(p##_cvtepi32_pd,pd,__m128i) \
    XFP_ONE(p##_cvtps_pd,pd,__m128) XFP_ONE(p##_cvtpd_ps,__m128,pd) \
    XFP_ONE(p##_cvtps_epi32,pi,ps) XFP_ONE(p##_cvttps_epi32,pi,ps) \
    XFP_ONE(p##_cvtpd_epi32,__m128i,pd) XFP_ONE(p##_cvttpd_epi32,__m128i,pd) \
    XFP_ONE(p##_cvtph_ps,ps,__m128i) XFP_IMM1(p##_cvtps_ph,__m128i,ps,XFP_8)
XFP_CONVERT(_mm,__m128,__m128d,__m128i)
XFP_CONVERT(_mm256,__m256,__m256d,__m256i)
#endif
