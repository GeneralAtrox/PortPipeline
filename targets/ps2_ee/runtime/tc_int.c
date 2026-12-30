#include "tc_rt.h"

static void pair(Cpu *c, int pipe, u64 lo, u64 hi) {
    if (pipe) { c->lo1 = sx(lo); c->hi1 = sx(hi); }
    else { c->lo = sx(lo); c->hi = sx(hi); }
}
void ee_div(Cpu *c, int pipe, int uns, u64 a, u64 b) {
    s64 x = uns ? (s64)word(a) : (s64)(s32)(u32)a, y = uns ? (s64)word(b) : (s64)(s32)(u32)b;
    if (y) pair(c,pipe,(u64)(x / y),(u64)(x % y));
    else pair(c,pipe,x < 0 ? 1u : UINT32_MAX,(u64)x);
}
void mips_div32(Cpu *c, u64 a, u64 b) { ee_div(c,0,0,a,b); }
void mips_divu32(Cpu *c, u64 a, u64 b) { ee_div(c,0,1,a,b); }

static u64 product(int uns, u64 a, u64 b) {
    return uns ? word(a) * word(b) : sx(a) * sx(b);
}
void ee_mult(Cpu *c, int pipe, int uns, u32 d, u64 a, u64 b) {
    u64 p = product(uns,a,b);
    pair(c,pipe,p,p >> 32);
    if (d) c->r[d] = sx(p);
}
void ee_madd(Cpu *c, int pipe, int uns, u32 d, u64 a, u64 b) {
    u64 old = pipe ? word(c->lo1) | c->hi1 << 32 : word(c->lo) | c->hi << 32;
    old += product(uns,a,b);
    pair(c,pipe,old,old >> 32);
    if (d) c->r[d] = sx(old);
}
u64 mips_add(Cpu *c, u64 a, u64 b, int wide, int sub) {
    u64 sum = sub ? a - b : a + b;
    u64 sign = wide ? 1ull << 63 : 1ull << 31;
    if ((a ^ sum) & (sub ? a ^ b : ~(a ^ b)) & sign) c->fault = 12;
    return wide ? sum : sx(sum);
}

/* Little-endian unaligned pairs, on the aligned word or doubleword that holds the address. */
u64 mips_lwl(Cpu *c, u32 a, u64 b) {
    u32 n = (a & 3) * 8, m = (u32)rd(c,a & ~3u,4);
    return sx(((u32)b & (0x00ffffffu >> n)) | m << (24 - n));
}
u64 mips_lwr(Cpu *c, u32 a, u64 b) {
    u32 n = (a & 3) * 8, m = (u32)rd(c,a & ~3u,4);
    if (!n) return sx(m);
    return (b & ~(u64)UINT32_MAX) | ((u32)b & ~(UINT32_MAX >> n)) | m >> n;
}
u64 mips_ldl(Cpu *c, u32 a, u64 b) {
    u32 n = (a & 7) * 8;
    u64 m = rd(c,a & ~7u,8);
    return (b & (0x00ffffffffffffffull >> n)) | m << (56 - n);
}
u64 mips_ldr(Cpu *c, u32 a, u64 b) {
    u32 n = (a & 7) * 8;
    u64 m = rd(c,a & ~7u,8);
    return n ? (b & ~(UINT64_MAX >> n)) | m >> n : m;
}
static void part(Cpu *c, u32 a, u64 b, u32 size, int left) {
    u32 k = a & (size - 1), i;
    if (left) for (i = 0; i <= k; ++i) wr(c,a - k + i,1,b >> 8 * (size - 1 - k + i));
    else for (i = k; i < size; ++i) wr(c,a - k + i,1,b >> 8 * (i - k));
}
void mips_swl(Cpu *c, u32 a, u64 b) { part(c,a,b,4,1); }
void mips_swr(Cpu *c, u32 a, u64 b) { part(c,a,b,4,0); }
void mips_sdl(Cpu *c, u32 a, u64 b) { part(c,a,b,8,1); }
void mips_sdr(Cpu *c, u32 a, u64 b) { part(c,a,b,8,0); }
