#include "tc_rt.h"
#include <intrin.h>

/* The EE's float: exponent 255 is an ordinary number, exponent 0 is zero, every result is truncated. */
#define SIGN 0x80000000u
#define EXP(x) ((s32)((x) >> 23 & 255))
#define MAN(x) (((x) & 0x7fffffu) | 0x800000u)

/* mantissa * 2^(exponent - 150), a mantissa of any width */
static u32 finish(u32 sign, u64 mantissa, s32 exponent, u32 *flags) {
    unsigned long top;
    *flags = 0;
    if (!_BitScanReverse64(&top,mantissa)) return sign;
    exponent += (s32)top - 23;
    mantissa = top > 23 ? mantissa >> (top - 23) : mantissa << (23 - top);
    if (exponent > 255) { *flags = EE_OVER; return sign | EE_BIG; }
    if (exponent <= 0) { *flags = EE_UNDER; return sign; }
    return sign | (u32)exponent << 23 | ((u32)mantissa & 0x7fffffu);
}

u32 ps_add(u32 a, u32 b, u32 *flags) {
    s32 gap;
    u32 big, small_;
    *flags = 0;
    if (!EXP(a)) return EXP(b) ? b : a & b & SIGN;
    if (!EXP(b)) return a;
    if (EXP(a) < EXP(b)) { u32 swap = a; a = b; b = swap; }
    gap = EXP(a) - EXP(b);
    /* one bit below the larger operand's last place survives alignment */
    big = MAN(a) << 1;
    small_ = gap > 24 ? 0 : (MAN(b) << 1) >> gap;
    if (!((a ^ b) & SIGN)) return finish(a & SIGN,(u64)big + small_,EXP(a) - 1,flags);
    if (big == small_) return 0;
    if (big > small_) return finish(a & SIGN,big - small_,EXP(a) - 1,flags);
    return finish(b & SIGN,small_ - big,EXP(a) - 1,flags);
}

u32 ps_mul(u32 a, u32 b, u32 *flags) {
    u32 sign = (a ^ b) & SIGN;
    *flags = 0;
    if (!EXP(a) || !EXP(b)) return sign;
    return finish(sign,(u64)MAN(a) * MAN(b),EXP(a) + EXP(b) - 150,flags);
}

/* b is not zero. */
u32 ps_div(u32 a, u32 b) {
    u32 unused;
    if (!EXP(a)) return (a ^ b) & SIGN;
    return finish((a ^ b) & SIGN,((u64)MAN(a) << 32) / MAN(b),EXP(a) - EXP(b) + 118,&unused);
}

u32 ps_sqrt(u32 a) {
    u64 value, root = 0, bit = 1ull << 23;
    s32 e = EXP(a) - 127;
    if (!EXP(a)) return 0;
    value = (u64)MAN(a) << (23 + (e & 1));
    for (; bit; bit >>= 1) if ((root | bit) * (root | bit) <= value) root |= bit;
    return (u32)((e >> 1) + 127) << 23 | ((u32)root & 0x7fffffu);
}

u32 ps_to_int(u32 a, u32 fraction) {
    s32 e = EXP(a) + (s32)fraction - 150;
    u32 v;
    if (!EXP(a)) return 0;
    if (e >= 8) return a & SIGN ? SIGN : EE_BIG;
    v = e >= 0 ? MAN(a) << e : e > -32 ? MAN(a) >> -e : 0;
    return a & SIGN ? 0u - v : v;
}

u32 ps_from_int(u32 a, u32 fraction) {
    u32 unused;
    return finish(a & SIGN,a & SIGN ? 0u - a : a,150 - (s32)fraction,&unused);
}

static s64 rank(u32 a) { return a & SIGN ? -(s64)(a & EE_BIG) : (s64)a; }
int ps_compare(u32 a, u32 b) {
    s64 x = EXP(a) ? rank(a) : 0, y = EXP(b) ? rank(b) : 0;
    return x < y ? -1 : x > y;
}
u32 ps_pick(u32 a, u32 b, int larger) {
    s32 x = (s32)a, y = (s32)b;
    int first = x > y;
    if (x < 0 && y < 0) first = x < y;
    return first == larger ? a : b;
}

static u32 note(Cpu *c, u32 bits, u32 flags) {
    c->fcsr &= ~0xc000u;
    if (flags == EE_OVER) c->fcsr |= 0x8010u;
    if (flags == EE_UNDER) c->fcsr |= 0x4008u;
    return bits;
}
u32 ee_clear(Cpu *c, u32 bits) { return note(c,bits,0); }
u32 ee_add(Cpu *c, u32 a, u32 b) {
    u32 flags, v = ps_add(a,b,&flags);
    return note(c,v,flags);
}
u32 ee_sub(Cpu *c, u32 a, u32 b) { return ee_add(c,a,b ^ SIGN); }
u32 ee_mul(Cpu *c, u32 a, u32 b) {
    u32 flags, v = ps_mul(a,b,&flags);
    return note(c,v,flags);
}
u32 ee_mac(Cpu *c, u32 a, u32 b, int sub) {
    u32 first, flags, p = ps_mul(a,b,&first);
    u32 v = ps_add(c->acc,sub ? p ^ SIGN : p,&flags);
    return note(c,v,first == EE_OVER ? first : flags);
}
u32 ee_fdiv(Cpu *c, u32 a, u32 b) {
    c->fcsr &= ~0x30000u;
    if (EXP(b)) return ps_div(a,b);
    c->fcsr |= EXP(a) ? 0x10020u : 0x20040u;
    return ((a ^ b) & SIGN) | EE_BIG;
}
static u32 root_of(Cpu *c, u32 b) {
    if (b & SIGN) c->fcsr |= 0x20040u;
    return ps_sqrt(b);
}
u32 ee_sqrt(Cpu *c, u32 b) {
    c->fcsr &= ~0x30000u;
    return EXP(b) ? root_of(c,b) : b & SIGN;
}
u32 ee_rsqrt(Cpu *c, u32 a, u32 b) {
    c->fcsr &= ~0x30000u;
    if (EXP(b)) return ps_div(a,root_of(c,b));
    c->fcsr |= 0x10020u;
    return ((a ^ b) & SIGN) | EE_BIG;
}
void ee_condition(Cpu *c, int truth) {
    c->fcsr = (c->fcsr & ~0x800000u) | (truth ? 0x800000u : 0);
}
