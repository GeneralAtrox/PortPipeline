#include "tc_rt.h"
#include <math.h>
#include <float.h>
#include <fenv.h>
#include <string.h>

u64 fp_get(const Cpu *c, u32 reg, u32 bits) {
    int pair = !(c->cp[12] & 0x4000000u);
    u64 raw = c->f[pair ? reg & ~1u : reg];
    if (bits==64) return raw;
    return word(raw >> (pair && (reg&1) ? 32 : 0));
}
void fp_set(Cpu *c, u32 reg, u32 bits, u64 v) {
    int pair = !(c->cp[12] & 0x4000000u);
    u64 *raw = &c->f[pair ? reg & ~1u : reg];
    u32 shift = pair && (reg&1) ? 32u : 0u;
    if (bits==64) *raw = v;
    else *raw = (*raw & ~(0xffffffffull<<shift)) | (word(v)<<shift);
}

static double integral(double x, u32 mode) {
    double low;
    switch (mode & 3) {
    case 1: return trunc(x);
    case 2: return ceil(x);
    case 3: return floor(x);
    default:
        low = floor(x);
        if (x-low == 0.5) return fmod(low,2.0)==0.0 ? low : low+1;
        return round(x);
    }
}
u32 mips_cvt_w_d(double x, u32 mode) {
    double y = integral(x,mode);
    return y>=-2147483648.0 && y<2147483648.0 ? (u32)(s32)y : INT32_MAX;
}
u32 mips_cvt_w_s(float x,u32 mode) { return mips_cvt_w_d(x,mode); }
u32 mips_trunc_w_s(float x) { return mips_cvt_w_s(x,1); }
u32 mips_trunc_w_d(double x) { return mips_cvt_w_d(x,1); }

static void flag(Cpu *c,u32 flags) {
    c->fcsr |= flags<<12;
    if ((c->fcsr>>7) & flags) c->fault = 15;
    else c->fcsr |= flags<<2;
}
static double unpack(u64 raw,u32 bits,int flush) {
    double x;
    if (bits==32) {
        float f;
        memcpy(&f,&raw,4);
        x = f;
    } else memcpy(&x,&raw,8);
    if (flush && fabs(x)<(bits==32 ? FLT_MIN : DBL_MIN)) return copysign(0.0,x);
    return x;
}
static u64 arithmetic(Cpu *c,u32 fmt,u32 op,u64 raw,double x,double y,u32 bits) {
    static const int rounding[] = {FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD};
    int old = fegetround(), status;
    double z;
    u64 result = 0;
    fesetround(rounding[c->fcsr & 3]);
    feclearexcept(FE_ALL_EXCEPT);
    if (bits==32) {
        float a = (float)x, b = (float)y, f;
        feclearexcept(FE_ALL_EXCEPT);
        switch (op) {
        case 0: f = a+b; break;
        case 1: f = a-b; break;
        case 2: f = a*b; break;
        case 3: f = a/b; break;
        case 4: f = sqrtf(a); break;
        default: f = fmt==21 ? (float)(s64)raw : fmt==20 ? (float)(s32)raw : (float)x;
        }
        z = f;
        memcpy(&result,&f,4);
    } else {
        switch (op) {
        case 0: z = x+y; break;
        case 1: z = x-y; break;
        case 2: z = x*y; break;
        case 3: z = x/y; break;
        case 4: z = sqrt(x); break;
        default: z = fmt==21 ? (double)(s64)raw : fmt==20 ? (double)(s32)raw : x;
        }
        memcpy(&result,&z,8);
    }
    status = fetestexcept(FE_ALL_EXCEPT);
    fesetround(old);
    if (isnan(z)) { flag(c,16); return bits==32 ? 0x7fbfffffull : 0x7ff7ffffffffffffull; }
    if (status & FE_DIVBYZERO) flag(c,8);
    if (status & FE_OVERFLOW) flag(c,5);
    if (status & FE_UNDERFLOW) flag(c,3);
    if (status & FE_INEXACT) flag(c,1);
    if ((c->fcsr & 0x1000000u) && z!=0 && fabs(z)<(bits==32 ? FLT_MIN : DBL_MIN)) {
        flag(c,3);
        return result & (1ull<<(bits-1));
    }
    return result;
}

void mips_fp(Cpu *c,u32 fmt,u32 t,u32 s,u32 d,u32 op) {
    u32 bits = fmt&1 ? 64u : 32u;
    u64 raw = fp_get(c,s,bits), sign = 1ull<<(bits-1), v;
    int flush = (c->fcsr & 0x1000000u)!=0;
    double x = unpack(raw,bits,flush), y = unpack(fp_get(c,t,bits),bits,flush);
    c->fcsr &= ~0x3f000u;
    if (op>=48) {
        int un = isnan(x) || isnan(y);
        int cond = ((op&1) && un) || ((op&2) && x==y) || ((op&4) && x<y);
        if (un && (op&8)) flag(c,16);
        c->fcsr = (c->fcsr & ~0x800000u) | ((u32)cond<<23);
        return;
    }
    if (op>=5 && op<=7) v = op==5 ? raw & ~sign : op==7 ? raw^sign : raw;
    else if ((op>=8 && op<=15) || op==36 || op==37) {
        u32 mode = op>=36 ? c->fcsr : op;
        double z = integral(x,mode);
        double limit;
        bits = op<12 || op==37 ? 64u : 32u;
        limit = bits==64 ? 9223372036854775808.0 : 2147483648.0;
        if (!(z>=-limit && z<limit)) { v = (1ull<<(bits-1))-1; flag(c,16); }
        else { v = (u64)(s64)z; if (x!=z) flag(c,1); }
    } else {
        if (op==32 || op==33) bits = op==32 ? 32u : 64u;
        v = arithmetic(c,fmt,op,raw,x,y,bits);
    }
    fp_set(c,d,bits,v);
}
