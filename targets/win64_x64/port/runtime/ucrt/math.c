/* Windows x64 scalar FP arguments use the positional XMM registers. */
#include "ucrt.h"
#include <math.h>
#include <float.h>
#include <fenv.h>

/* Keep the base scalar kernels and translate the CRT error immediately.
   An inlined hardware square root can produce a NaN without setting errno. */
u64 uc_core_math(Machine *m,const char *name)
{
    if(IS("frexp") && !uc_range(m,A(1),4,1)) return uc_fail(m,EINVAL,0);
    int saved=errno;
    errno=0;
    int domain=0;
    if(IS("sqrtf")){
        float f;memcpy(&f,m->cpu.ymm,4);
        domain=f<0;f=sqrtf(f);memcpy(m->cpu.ymm,&f,4);
    }else{
        domain=IS("sqrt") && w_double(m,0)<0;
        w_delta(m,name);
    }
    int error=domain?EDOM:errno;
    errno=saved;
    return error?uc_fail(m,error,0):0;
}

static u64 round_value(Machine *m,const char *name,double x)
{
    fenv_t saved;
    static const int modes[]={FE_TONEAREST,FE_DOWNWARD,FE_UPWARD,FE_TOWARDZERO};
    fegetenv(&saved);
    fesetround(modes[(m->cpu.fp.mxcsr>>13)&3]);
    double y=IS("llround") || IS("lround") || IS("lroundf")?round(x):rint(x);
    fesetenv(&saved);
    if(IS("llrintf") || IS("llround")){
        if(!isfinite(y) || y>=0x1p63 || y< -0x1p63) return uc_fail(m,EDOM,1ull<<63);
        return (u64)(s64)y;
    }
    if(IS("rint")){memcpy(m->cpu.ymm,&y,8);return 0;}
    if(!isfinite(y) || y>INT_MAX || y<INT_MIN) return uc_fail(m,EDOM,0x80000000u);
    return (u32)(s32)y;
}

u64 uc_math(Machine *m,const char *name)
{
    double x=w_double(m,0),y=w_double(m,1),z=0;
    float a,b,c=0;
    memcpy(&a,m->cpu.ymm,4);memcpy(&b,m->cpu.ymm+1,4);
    if(IS("llround")) return round_value(m,name,x);
    if(IS("_fdtest")){
        if(!uc_range(m,A(0),4,0)) return uc_fail(m,EINVAL,0);
        memcpy(&a,R(A(0),4),4);return (u32)fpclassify(a);
    }
    if(IS("_dpcomp") || IS("_fdpcomp")){
        if(IS("_fdpcomp")){x=a;y=b;}
        return x<y?1:x==y?2:x>y?4:0;
    }
    if(IS("nan")){z=nan("");memcpy(m->cpu.ymm,&z,8);return 0;}
    if(IS("llrintf")) return round_value(m,name,a);
    if(IS("div")){
        s32 n=(s32)A(0),d=(s32)A(1);
        if(!d || (n==INT_MIN && d==-1)) return uc_fail(m,EDOM,0);
        return ((u64)(u32)(n%d)<<32)|(u32)(n/d);
    }
    if(IS("_dtest")){
        if(!uc_range(m,A(0),8,0)) return uc_fail(m,EINVAL,0);
        memcpy(&x,R(A(0),8),8);
    }
    if(IS("_ldclass") || IS("_dclass") || IS("_dtest")) return (u32)fpclassify(x);
    if(IS("_fdclass")) return (u32)fpclassify(a);
    if(IS("_dsign")) return signbit(x)?0x8000:0;
    if(IS("_fdsign")) return signbit(a)?0x8000:0;
    if(IS("_fpclass")) return (u32)_fpclass(x);
    if(IS("_finite")) return (u32)isfinite(x);
    if(IS("_isnan")) return (u32)isnan(x);
    if(IS("lrintf") || IS("lroundf")) return round_value(m,name,a);
    if(IS("rint") || IS("lrint") || IS("lround")) return round_value(m,name,x);
    int saved=errno;
    errno=0;
    if(IS("modf") || IS("modff")){
        int single=IS("modff");
        if(!uc_range(m,A(1),single?4:8,1)){errno=saved;return uc_fail(m,EINVAL,0);}
        if(single){
            c=modff(a,&b);memcpy(M(A(1),4),&b,4);memcpy(m->cpu.ymm,&c,4);
        }else{
            z=modf(x,&y);memcpy(M(A(1),8),&y,8);memcpy(m->cpu.ymm,&z,8);
        }
    }else if(IS("ilogb")){
        int result=ilogb(x);
        errno=saved;
        return !isfinite(x) || !x?uc_fail(m,EDOM,(u32)result):(u32)result;
    }else if(IS("lgammaf") || IS("coshf") || IS("acoshf") || IS("asinhf") || IS("atanhf") || IS("cbrtf") || IS("fmaf") || IS("fmaxf") || IS("fminf") ||
             IS("acosf") || IS("asinf") || IS("atanf") || IS("ceilf") || IS("copysignf") ||
             IS("exp2f") || IS("expf") || IS("fmodf") || IS("log10f") || IS("log2f") ||
             IS("logbf") || IS("logf") || IS("nextafterf") || IS("sinhf") || IS("tanhf") || IS("truncf")){
        if(IS("lgammaf")) c=lgammaf(a);
        else if(IS("coshf")) c=coshf(a);
        else if(IS("acoshf")) c=acoshf(a);
        else if(IS("asinhf")) c=asinhf(a);
        else if(IS("atanhf")) c=atanhf(a);
        else if(IS("cbrtf")) c=cbrtf(a);
        else if(IS("fmaf")){float t;memcpy(&t,m->cpu.ymm+2,4);c=fmaf(a,b,t);}
        else if(IS("fmaxf")) c=fmaxf(a,b);
        else if(IS("fminf")) c=fminf(a,b);
        else if(IS("acosf")) c=acosf(a);
        else if(IS("asinf")) c=asinf(a);
        else if(IS("atanf")) c=atanf(a);
        else if(IS("ceilf")) c=ceilf(a);
        else if(IS("copysignf")) c=copysignf(a,b);
        else if(IS("exp2f")) c=exp2f(a);
        else if(IS("expf")) c=expf(a);
        else if(IS("fmodf")) c=fmodf(a,b);
        else if(IS("log10f")) c=log10f(a);
        else if(IS("log2f")) c=log2f(a);
        else if(IS("logbf")) c=logbf(a);
        else if(IS("logf")) c=logf(a);
        else if(IS("nextafterf")) c=nextafterf(a,b);
        else if(IS("sinhf")) c=sinhf(a);
        else if(IS("tanhf")) c=tanhf(a);
        else c=truncf(a);
        memcpy(m->cpu.ymm,&c,4);
    }else{
        if(IS("lgamma") || IS("lgammal")) z=lgamma(x);
        else if(IS("remainder")) z=remainder(x,y);
        else if(IS("remquo")){
            if(!uc_range(m,A(2),4,1)){errno=saved;return uc_fail(m,EINVAL,0);}
            int q=0;z=remquo(x,y,&q);PUT(A(2),4,q);
        }
        else if(IS("acosh")) z=acosh(x);
        else if(IS("asinh")) z=asinh(x);
        else if(IS("atanh")) z=atanh(x);
        else if(IS("cbrt")) z=cbrt(x);
        else if(IS("copysign")) z=copysign(x,y);
        else if(IS("erf")) z=erf(x);
        else if(IS("erfc")) z=erfc(x);
        else if(IS("exp2")) z=exp2(x);
        else if(IS("expm1") || IS("expm1l")) z=expm1(x);
        else if(IS("fabs")) z=fabs(x);
        else if(IS("fma")) z=fma(x,y,w_double(m,2));
        else if(IS("fmax")) z=fmax(x,y);
        else if(IS("fmin")) z=fmin(x,y);
        else if(IS("hypot")) z=hypot(x,y);
        else if(IS("ldexp")) z=ldexp(x,(int)A(1));
        else if(IS("log1p") || IS("log1pl")) z=log1p(x);
        else if(IS("log2")) z=log2(x);
        else if(IS("nextafter")) z=nextafter(x,y);
        else z=trunc(x);
        memcpy(m->cpu.ymm,&z,8);
    }
    int error=errno;
    errno=saved;
    return error?uc_fail(m,error,0):0;
}
