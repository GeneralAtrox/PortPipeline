#include "tc_rt.h"
#include <intrin.h>

void mips_div32(Cpu *c, u64 a, u64 b) {
    s64 x = (s32)a, y = (s32)b;
    c->lo = sx((u64)(y ? x/y : (x<0 ? 1 : -1)));
    c->hi = sx((u64)(y ? x%y : x));
}
void mips_divu32(Cpu *c, u64 a, u64 b) {
    u32 x = (u32)a, y = (u32)b;
    c->lo = sx(y ? x/y : UINT32_MAX);
    c->hi = sx(y ? x%y : x);
}
void mips_ddiv64(Cpu *c, u64 a, u64 b) {
    s64 x = (s64)a, y = (s64)b;
    if (!y) { c->lo = x<0 ? 1ull : UINT64_MAX; c->hi = a; }
    else if (x==INT64_MIN && y == -1) { c->lo = a; c->hi = 0; }
    else { c->lo = (u64)(x/y); c->hi = (u64)(x%y); }
}
void mips_ddivu64(Cpu *c, u64 a, u64 b) {
    c->lo = b ? a/b : UINT64_MAX;
    c->hi = b ? a%b : a;
}
void mips_mult(Cpu *c, u64 a, u64 b, int wide, int uns) {
    if (wide) {
        c->lo = _umul128(a,b,&c->hi);
        if (!uns) {
            if ((s64)a<0) c->hi -= b;
            if ((s64)b<0) c->hi -= a;
        }
    } else {
        u64 p = uns ? word(a)*word(b) : sx(a)*sx(b);
        c->lo = sx(p);
        c->hi = sx(p>>32);
    }
}
u64 mips_add(Cpu *c, u64 a, u64 b, int wide, int sub) {
    u64 sum = sub ? a-b : a+b;
    u64 sign = wide ? 1ull<<63 : 1ull<<31;
    if ((a^sum) & (sub ? a^b : ~(a^b)) & sign) c->fault = 12;
    return wide ? sum : sx(sum);
}

static u64 merge(Cpu *c, u32 a, u64 b, u32 size, int left) {
    u32 shift = (left ? a%size : size-1-a%size)*8;
    u64 data = rd(c,a & ~(size-1),size);
    u64 mask = UINT64_MAX >> (64-8*size);
    u64 v = left ? (data<<shift) | (b & ~(mask<<shift)) :
                   (data>>shift) | (b & ~(mask>>shift));
    return size==4 ? sx(v) : v;
}
static void scatter(Cpu *c, u32 a, u64 b, u32 size, int left) {
    u32 n = left ? size-a%size : 1+a%size;
    u32 start = left ? a : a+1-n;
    u32 i;
    if (left) b >>= 8*(size-n);
    for (i=n; i>0; --i) wr(c,start+n-i,1,b >> (8*(i-1)));
}
u64 mips_lwl(Cpu *c,u32 a,u64 b) { return merge(c,a,b,4,1); }
u64 mips_lwr(Cpu *c,u32 a,u64 b) { return merge(c,a,b,4,0); }
u64 mips_ldl(Cpu *c,u32 a,u64 b) { return merge(c,a,b,8,1); }
u64 mips_ldr(Cpu *c,u32 a,u64 b) { return merge(c,a,b,8,0); }
void mips_swl(Cpu *c,u32 a,u64 b) { scatter(c,a,b,4,1); }
void mips_swr(Cpu *c,u32 a,u64 b) { scatter(c,a,b,4,0); }
void mips_sdl(Cpu *c,u32 a,u64 b) { scatter(c,a,b,8,1); }
void mips_sdr(Cpu *c,u32 a,u64 b) { scatter(c,a,b,8,0); }
