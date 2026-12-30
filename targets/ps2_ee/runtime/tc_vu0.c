#include "tc_rt.h"

#define ON(mask, k) ((mask) & (8u >> (k)))

static u32 source(const Cpu *c, u32 t, int src, int k) {
    if (src == 5) return c->q;
    if (src == 6) return c->vfi;
    return c->vf[t].w[src ? src - 1 : k];
}

static void lane(Cpu *c, u32 bits, u32 flags, int k) {
    u32 one = 8u >> k;
    if (!(bits & EE_BIG)) c->mac |= one;
    if (bits >> 31) c->mac |= one << 4;
    if (flags == EE_UNDER) c->mac |= one << 8;
    if (flags == EE_OVER) c->mac |= one << 12;
}

static void summary(Cpu *c) {
    u32 n, now = 0;
    for (n = 0; n < 4; ++n) if (c->mac >> 4*n & 15) now |= 1u << n;
    c->vstatus = (c->vstatus & 0xff0u) | now | now << 6;
}

void vu_arith(Cpu *c, int kind, u32 target, u32 mask, u32 s, u32 t, int src) {
    Q128 o = c->vf[target];
    int k;
    if (kind < VU_MAX) c->mac = 0;
    for (k = 0; k < 4; ++k) {
        u32 a = c->vf[s].w[k], b = source(c,t,src,k), v, flags;
        if (!ON(mask,k)) continue;
        if (kind >= VU_MAX) { o.w[k] = ps_pick(a,b,kind == VU_MAX); continue; }
        if (kind == VU_ADD || kind == VU_SUB) v = ps_add(a,kind == VU_SUB ? b ^ 0x80000000u : b,&flags);
        else {
            v = ps_mul(a,b,&flags);
            if (kind != VU_MUL) v = ps_add(c->vf[32].w[k],kind == VU_MSUB ? v ^ 0x80000000u : v,&flags);
        }
        lane(c,v,flags,k);
        o.w[k] = v;
    }
    if (kind < VU_MAX) summary(c);
    if (target) c->vf[target] = o;
}

void vu_outer(Cpu *c, u32 target, u32 s, u32 t, int subtract) {
    static const int next[4] = {1,2,0,1};
    Q128 o = c->vf[target];
    int k;
    c->mac = 0;
    for (k = 0; k < 3; ++k) {
        u32 flags, v = ps_mul(c->vf[s].w[next[k]],c->vf[t].w[next[k+1]],&flags);
        if (subtract) v = ps_add(c->vf[32].w[k],v ^ 0x80000000u,&flags);
        lane(c,v,flags,k);
        o.w[k] = v;
    }
    summary(c);
    if (target) c->vf[target] = o;
}

#define LANES(expr) int k; Q128 a = c->vf[s]; if (!t) return; \
    for (k = 0; k < 4; ++k) if (ON(mask,k)) c->vf[t].w[k] = (expr);
void vu_ftoi(Cpu *c, u32 t, u32 mask, u32 s, u32 fraction) { LANES(ps_to_int(a.w[k],fraction)) }
void vu_itof(Cpu *c, u32 t, u32 mask, u32 s, u32 fraction) { LANES(ps_from_int(a.w[k],fraction)) }
void vu_abs(Cpu *c, u32 t, u32 mask, u32 s) { LANES(a.w[k] & EE_BIG) }
void vu_move(Cpu *c, u32 t, u32 mask, u32 s, u32 rotate) { LANES(a.w[((u32)k + rotate) & 3]) }
void vu_from_vi(Cpu *c, u32 t, u32 mask, u32 s) {
    u32 v = (u32)(s32)(int16_t)c->vi[s];
    int k;
    if (t) for (k = 0; k < 4; ++k) if (ON(mask,k)) c->vf[t].w[k] = v;
}
void vu_set_vi(Cpu *c, u32 d, u32 value) { if (d) c->vi[d] = value & 0xffffu; }

void vu_clip(Cpu *c, u32 s, u32 t) {
    u32 limit = c->vf[t].w[3] & EE_BIG, now = 0;
    int k;
    for (k = 0; k < 3; ++k) {
        u32 v = c->vf[s].w[k];
        if (ps_compare(v,limit) > 0) now |= 1u << 2*k;
        if (ps_compare(v,limit | 0x80000000u) < 0) now |= 2u << 2*k;
    }
    c->clip = (c->clip << 6 | now) & 0xffffffu;
}

void vu_divide(Cpu *c, int kind, u32 a, u32 b) {
    u32 flags = 0;
    if (b & 0x7f800000u) {
        if (kind != VU_DIV) {
            if (b >> 31) flags = 0x10;
            b = ps_sqrt(b);
        }
        c->q = kind == VU_SQRT ? b : ps_div(a,b);
    } else if (kind == VU_SQRT) c->q = 0;
    else {
        flags = a & 0x7f800000u ? 0x20u : 0x10u;
        c->q = ((a ^ b) & 0x80000000u) | EE_BIG;
    }
    c->vstatus = (c->vstatus & 0xfcfu) | flags | flags << 6;
}

u64 vu_cfc(const Cpu *c, u32 reg) {
    if (reg < 16) return c->vi[reg];
    switch (reg) {
    case 16: return c->vstatus;
    case 17: return c->mac;
    case 18: return c->clip;
    case 20: return c->rnd & 0x7fffffu;
    case 21: return sx(c->vfi);
    default: return sx(c->q);
    }
}
void vu_ctc(Cpu *c, u32 reg, u64 value) {
    u32 v = (u32)value;
    if (reg < 16) { vu_set_vi(c,reg,v); return; }
    switch (reg) {
    case 16: c->vstatus = (c->vstatus & 0x3fu) | (v & 0xfc0u); break;
    case 18: c->clip = v & 0xffffffu; break;
    case 20: c->rnd = (v & 0x7fffffu) | 0x3f800000u; break;
    case 21: c->vfi = v; break;
    case 22: c->q = v; break;
    default: break;
    }
}
