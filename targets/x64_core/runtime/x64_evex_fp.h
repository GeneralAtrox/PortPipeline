/* Scalar kernels for the wider EVEX instructions. No host AVX-512 required. */
#ifndef X64_EVEX_FP_H
#define X64_EVEX_FP_H

/* Return status separately so SAE suppresses sticky flags as well as traps. */
static inline u64 xev_mant(u64 x,u32 imm,u32 mx,u32 *raised)
{
    const u64 sign=1ull<<63, one=0x3ff0000000000000ull, bit=1ull<<52;
    u64 s=(imm&4)?0:(x&sign), frac=x&(bit-1);
    u32 exp=(u32)(x>>52)&2047u;
    if (exp==2047 && frac) {
        if (!(frac&(bit>>1))) *raised|=1;
        return x|(bit>>1);
    }
    if (!exp && (!frac || (mx&64))) return s|one;
    if ((x&sign) && (imm&8)) {
        *raised|=1;
        return 0xfff8000000000000ull;
    }
    if (exp==2047) return s|one;
    if (!exp) {
        *raised|=2;
        /* Only the parity of the normalized exponent matters. */
        exp=1;
        while (!(frac&bit)) { frac<<=1; exp^=1; }
        frac-=bit;
    }
    u32 mode=imm&3;
    int half=mode==2 || (mode==1 && !(exp&1)) || (mode==3 && (frac&(bit>>1)));
    return s|(one-(half?bit:0))|frac;
}

/* VRCP14 has no FP exceptions. VRCP28 and VRSQRT28 always use DAZ/FTZ
   and signal only invalid or divide by zero. Use nearest reciprocal within
   the approximation bound, without leaking host precision/underflow flags. */
static inline u64 xev_recip(u64 x,int single,int root,int er,u32 mx,u32 *raised)
{
    u64 sign=single?0x80000000ull:0x8000000000000000ull;
    u64 inf=single?0x7f800000ull:0x7ff0000000000000ull;
    u64 quiet=single?0x400000ull:0x8000000000000ull;
    u64 mag=x&(sign-1);
    if (mag>inf) {
        if (er && !(mag&quiet)) *raised|=1;
        return x|quiet;
    }
    if (!mag || (mag<2*quiet && (er || (mx&64)))) {
        if (er) *raised|=4;
        return (x&sign)|inf;
    }
    if (root && (x&sign)) {
        *raised|=1;
        return sign|inf|quiet;
    }
    if (mag==inf) return x&sign;
    if (single) {
        u32 bits=xb_u(root?(float)(1.0/sqrt((double)xb_f((u32)x))):1.0f/xb_f((u32)x));
        if ((er || (mx&0x8000)) && !(bits&0x7f800000u)) bits&=0x80000000u;
        return bits;
    }
    double d;
    memcpy(&d,&x,8);
    d=1.0/(root?sqrt(d):d);
    memcpy(&x,&d,8);
    return (x&inf) || (!er && !(mx&0x8000)) ? x : (x&sign);
}

static inline u64 xev_double(u64 x,u64 y,int mul)
{
    __m128d a=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)x));
    __m128d b=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)y));
    __m128d v=mul?xsse_mul_sd(a,b):_mm_sub_sd(a,b);
    return (u64)_mm_cvtsi128_si64(_mm_castpd_si128(v));
}

static inline u32 xev_fused(u32 x,u32 y,u32 acc,int mode)
{
    __m128 a=_mm_set_ss(xb_f(x)), b=_mm_set_ss(xb_f(y)), d=_mm_set_ss(xb_f(acc));
    __m128 v=mode==3?_mm_fnmsub_ss(a,b,d):mode==2?_mm_fnmadd_ss(a,b,d):
             mode==1?_mm_fmsub_ss(a,b,d):_mm_fmadd_ss(a,b,d);
    XFP_OBSERVE(__m128,v);
    if (xb_isnan(x)) return x|0x400000u;
    if (xb_isnan(y)) return y|0x400000u;
    if (xb_isnan(acc)) return acc|0x400000u;
    return xb_u(_mm_cvtss_f32(v));
}

static inline u64 xev_exponent(u64 x,u32 mx,u32 *raised)
{
    u64 frac=x&0xfffffffffffffull;
    int exp=(int)((x>>52)&2047);
    if (exp==2047) {
        if (!frac) return 0x7ff0000000000000ull;
        if (!(frac&(1ull<<51))) *raised|=1;
        return x|(1ull<<51);
    }
    if (!exp) {
        if (!frac || (mx&64)) return 0xfff0000000000000ull;
        *raised|=2;
        exp=1;
        while (!(frac&(1ull<<52))) { frac<<=1; --exp; }
    }
    double d=(double)(exp-1023);
    memcpy(&x,&d,8);
    return x;
}

/* Scale in the exponent, so large finite inputs cannot overflow. */
static inline u32 xev_roundscale(u32 x,u32 imm,u32 mx,u32 *raised)
{
    u32 mag=x&0x7fffffffu, sign=x^mag, scale=imm>>4;
    u32 mode=(imm&4)?(mx>>13)&3u:imm&3u;
    if (mag>0x7f800000u) {
        if (!(mag&0x400000u)) *raised|=1;
        return x|0x400000u;
    }
    if (!mag || ((mx&64) && mag<0x800000u)) return sign;
    u32 exp=(mag>>23)+scale;
    if (exp>=150) return x;
    u32 step=exp<127?0:(1u<<(150-exp));
    u32 floorbits=mag&~(step-1);
    if (floorbits==mag) return x;
    if (!(imm&8)) *raised|=32;
    u32 half=step?step/2:((126u-scale)<<23);
    u32 lost=mag-floorbits;
    int up=mode==0?(lost>half || (lost==half && (floorbits&step)!=0)):
           mode==1?sign!=0:mode==2?sign==0:0;
    return sign|(floorbits+(up?(step?step:((127u-scale)<<23)):0));
}

static inline u64 xev_roundscale64(u64 x,u32 imm,u32 mx,u32 *raised)
{
    u64 mag=x&INT64_MAX, sign=x^mag;
    u32 scale=imm>>4, exp=(u32)(mag>>52)+scale;
    if (mag>0x7ff0000000000000ull) {
        if (!(mag&(1ull<<51))) *raised|=1;
        return x|(1ull<<51);
    }
    if (!mag || ((mx&64) && mag<(1ull<<52))) return sign;
    if (exp>=1075) return x;
    u64 step=exp<1023?0:(1ull<<(1075-exp));
    u64 base=mag&~(step-1), lost=mag-base;
    if (!lost) return x;
    if (!(imm&8)) *raised|=32;
    u64 half=step?step/2:((1022ull-scale)<<52);
    u32 mode=(imm&4)?(mx>>13)&3u:imm&3u;
    int up=mode==0?(lost>half || (lost==half && (base&step)!=0)):
           mode==1?sign!=0:mode==2?sign==0:0;
    return sign|(base+(up?(step?step:((1023ull-scale)<<52)):0));
}

/* FPCLASS has no SIMD exceptions, even on signaling NaNs. A negative
   subnormal can match both the denormal and negative finite categories. */
static inline int xev_class64(u64 x,u32 imm,u32 mx)
{
    u64 mag=x&INT64_MAX;
    u32 neg=(u32)(x>>63);
    if (mag>0x7ff0000000000000ull) return (imm&((mag&(1ull<<51))?1:128))!=0;
    if (mag==0x7ff0000000000000ull) return (imm&(8u<<neg))!=0;
    if (!mag || ((mx&64) && mag<(1ull<<52))) return (imm&(2u<<neg))!=0;
    return (neg && (imm&64)) || (mag<(1ull<<52) && (imm&32));
}

static inline u64 xev_sqrt64(u64 x)
{
    __m128d a=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)x));
    return (u64)_mm_cvtsi128_si64(_mm_castpd_si128(_mm_sqrt_sd(a,a)));
}

static inline u64 xev_limit64(u64 x,u64 y,int maximum)
{
    __m128d a=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)x));
    __m128d b=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)y));
    __m128d v=maximum?_mm_max_sd(a,b):_mm_min_sd(a,b);
    return (u64)_mm_cvtsi128_si64(_mm_castpd_si128(v));
}

static inline u64 xev_pd(u64 x,u64 y,u64 add,u32 op)
{
    __m128d a=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)x));
    __m128d b=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)y));
    __m128d c=_mm_castsi128_pd(_mm_cvtsi64_si128((s64)add));
    __m128d v=op==0?xsse_add_sd(a,b):op==1?_mm_div_sd(a,b):
              op==4?_mm_fnmadd_sd(a,b,c):op==3?_mm_fmsub_sd(a,b,c):_mm_fmadd_sd(a,b,c);
    XFP_OBSERVE(__m128d,v);
    if (op>=2) {
        u64 args[3]={x,y,add};
        for (u32 j=0;j<3;++j)
            if ((args[j]&INT64_MAX)>0x7ff0000000000000ull) return args[j]|(1ull<<51);
    }
    return (u64)_mm_cvtsi128_si64(_mm_castpd_si128(v));
}

static inline int xev_status(X64Cpu *c,u32 saved,u32 raised,u64 pc)
{
    _mm_setcsr(saved);
    c->fp.mxcsr|=raised;
    if (!(raised&~(c->fp.mxcsr>>7))) return 1;
    xtrap(c,pc,19);
    return 0;
}
#endif
