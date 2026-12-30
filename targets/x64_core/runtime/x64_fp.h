/* SSE arithmetic with the hardware's operand order. Compilers may commute ADD
   and MUL, which swaps the NaN payload the guest sees. Clang emits the exact
   instruction. The vex3 prefix stops its assembler from exchanging the operands
   to reach a shorter encoding. MSVC repairs the payload only when a result lane is a NaN, and
   the upper lanes of a scalar result always come from the left operand. */
#ifndef X64_FP_H
#define X64_FP_H

/* Preserve guest NaN payload priority even if the host exchanges operands.
   Test the result with integer lanes. An upper lane can hold a signalling NaN. */
static inline __m128 xnan_16_ps(__m128 left,__m128 result)
{
    __m128i seen=_mm_cmpgt_epi32(_mm_and_si128(_mm_castps_si128(result),_mm_set1_epi32(INT32_MAX)),_mm_set1_epi32(0x7f800000));
    if(!_mm_movemask_epi8(seen)) return result;
    __m128i a=_mm_castps_si128(left);
    __m128i mag=_mm_and_si128(a,_mm_set1_epi32(INT32_MAX));
    __m128i nan=_mm_cmpgt_epi32(mag,_mm_set1_epi32(0x7f800000));
    __m128i quiet=_mm_or_si128(a,_mm_set1_epi32(0x00400000));
    return _mm_blendv_ps(result,_mm_castsi128_ps(quiet),_mm_castsi128_ps(nan));
}
static inline __m128d xnan_16_pd(__m128d left,__m128d result)
{
    __m128i seen=_mm_cmpgt_epi64(_mm_and_si128(_mm_castpd_si128(result),_mm_set1_epi64x(INT64_MAX)),_mm_set1_epi64x(0x7ff0000000000000ll));
    if(!_mm_movemask_epi8(seen)) return result;
    __m128i a=_mm_castpd_si128(left);
    __m128i mag=_mm_and_si128(a,_mm_set1_epi64x(INT64_MAX));
    __m128i nan=_mm_cmpgt_epi64(mag,_mm_set1_epi64x(0x7ff0000000000000ll));
    __m128i quiet=_mm_or_si128(a,_mm_set1_epi64x(0x0008000000000000ll));
    return _mm_blendv_pd(result,_mm_castsi128_pd(quiet),_mm_castsi128_pd(nan));
}
static inline __m256 xnan_32_ps(__m256 left,__m256 result)
{
    __m256i seen=_mm256_cmpgt_epi32(_mm256_and_si256(_mm256_castps_si256(result),_mm256_set1_epi32(INT32_MAX)),_mm256_set1_epi32(0x7f800000));
    if(!_mm256_movemask_epi8(seen)) return result;
    __m256i a=_mm256_castps_si256(left);
    __m256i mag=_mm256_and_si256(a,_mm256_set1_epi32(INT32_MAX));
    __m256i nan=_mm256_cmpgt_epi32(mag,_mm256_set1_epi32(0x7f800000));
    __m256i quiet=_mm256_or_si256(a,_mm256_set1_epi32(0x00400000));
    return _mm256_blendv_ps(result,_mm256_castsi256_ps(quiet),_mm256_castsi256_ps(nan));
}
static inline __m256d xnan_32_pd(__m256d left,__m256d result)
{
    __m256i seen=_mm256_cmpgt_epi64(_mm256_and_si256(_mm256_castpd_si256(result),_mm256_set1_epi64x(INT64_MAX)),_mm256_set1_epi64x(0x7ff0000000000000ll));
    if(!_mm256_movemask_epi8(seen)) return result;
    __m256i a=_mm256_castpd_si256(left);
    __m256i mag=_mm256_and_si256(a,_mm256_set1_epi64x(INT64_MAX));
    __m256i nan=_mm256_cmpgt_epi64(mag,_mm256_set1_epi64x(0x7ff0000000000000ll));
    __m256i quiet=_mm256_or_si256(a,_mm256_set1_epi64x(0x0008000000000000ll));
    return _mm256_blendv_pd(result,_mm256_castsi256_pd(quiet),_mm256_castsi256_pd(nan));
}

#ifdef __clang__
#define XSSE(name,ty,insn,select) \
    static __forceinline ty xsse_##name(ty a,ty b) \
    { ty r; __asm__ volatile("%{vex3%} " insn " %2,%1,%0":"=x"(r):"x"(a),"x"(b)); return r; }
#else
#define XSSE(name,ty,insn,select) \
    static __forceinline ty xsse_##name(ty a,ty b) \
    { ty r=_mm_##name(a,b); return select; }
#endif
XSSE(add_ps,__m128,"vaddps",xnan_16_ps(a,r))
XSSE(mul_ps,__m128,"vmulps",xnan_16_ps(a,r))
XSSE(add_pd,__m128d,"vaddpd",xnan_16_pd(a,r))
XSSE(mul_pd,__m128d,"vmulpd",xnan_16_pd(a,r))
XSSE(add_ss,__m128,"vaddss",_mm_move_ss(a,xnan_16_ps(a,r)))
XSSE(mul_ss,__m128,"vmulss",_mm_move_ss(a,xnan_16_ps(a,r)))
XSSE(add_sd,__m128d,"vaddsd",_mm_move_sd(a,xnan_16_pd(a,r)))
XSSE(mul_sd,__m128d,"vmulsd",_mm_move_sd(a,xnan_16_pd(a,r)))

/* CF, PF and ZF exactly as COMISx and UCOMISx leave them. LAHF reads them inside
   the statement: LLVM 19 can place an EFLAGS writer between two flag outputs. */
#ifdef __clang__
#define XCOMI(name,ty,insn,fallback) \
    static __forceinline u32 name(ty a,ty b) \
    { u32 f; __asm__ volatile(insn " %2,%1\n\tlahf":"=a"(f):"x"(a),"x"(b):"cc"); return (f>>8)&0x45u; }
#else
#define XCOMI(name,ty,insn,fallback) \
    static __forceinline u32 name(ty a,ty b) { return fallback; }
static __forceinline u32 xsse_order(__m128 a,__m128 b,int signal)
{
    /* MSVC can discard a comparison used only for its MXCSR side effect.
       Make the required signaling/quiet predicate determine the flags. */
    __m128 un=signal?_mm_cmp_ss(a,b,_CMP_UNORD_S):_mm_cmp_ss(a,b,_CMP_UNORD_Q);
    if(_mm_movemask_ps(un)&1) return 69u;
    return _mm_comilt_ss(a,b)?1u:_mm_comieq_ss(a,b)?64u:0u;
}
#endif
XCOMI(xsse_comiss,__m128,"vcomiss",xsse_order(a,b,1))
XCOMI(xsse_ucomiss,__m128,"vucomiss",xsse_order(a,b,0))
XCOMI(xsse_comisd,__m128d,"vcomisd",xb_compare_pd(a,b,1))
XCOMI(xsse_ucomisd,__m128d,"vucomisd",xb_compare_pd(a,b,0))
#include "x64_fp_checked.h"
#endif
