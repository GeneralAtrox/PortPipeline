#include "tc_rt.h"

Q128 ee_get(const Cpu *c, u32 reg) {
    Q128 q;
    q.d[0] = c->r[reg];
    q.d[1] = c->rh[reg];
    return q;
}
void ee_set(Cpu *c, u32 reg, Q128 value) {
    if (!reg) return;
    c->r[reg] = value.d[0];
    c->rh[reg] = value.d[1];
}

/* a is rs, b is rt, o the result. */
#define OP(name, ...) void ee_##name(Cpu *c, u32 d, u32 s, u32 t) { \
    Q128 a = ee_get(c,s), b = ee_get(c,t), o; int i; __VA_ARGS__ ee_set(c,d,o); }
#define EACH(n) for (i = 0; i < (n); ++i)

static s64 fit(s64 v, s64 low, s64 high) { return v < low ? low : v > high ? high : v; }

OP(paddw, EACH(4) o.w[i] = a.w[i] + b.w[i];)
OP(psubw, EACH(4) o.w[i] = a.w[i] - b.w[i];)
OP(paddh, EACH(8) o.h[i] = (uint16_t)(a.h[i] + b.h[i]);)
OP(psubh, EACH(8) o.h[i] = (uint16_t)(a.h[i] - b.h[i]);)
OP(paddb, EACH(16) o.b[i] = (uint8_t)(a.b[i] + b.b[i]);)
OP(psubb, EACH(16) o.b[i] = (uint8_t)(a.b[i] - b.b[i]);)
OP(pcgtw, EACH(4) o.w[i] = a.sw[i] > b.sw[i] ? UINT32_MAX : 0;)
OP(pcgth, EACH(8) o.h[i] = a.sh[i] > b.sh[i] ? 0xffff : 0;)
OP(pcgtb, EACH(16) o.b[i] = a.sb[i] > b.sb[i] ? 0xff : 0;)
OP(pceqw, EACH(4) o.w[i] = a.w[i] == b.w[i] ? UINT32_MAX : 0;)
OP(pceqh, EACH(8) o.h[i] = a.h[i] == b.h[i] ? 0xffff : 0;)
OP(pceqb, EACH(16) o.b[i] = a.b[i] == b.b[i] ? 0xff : 0;)
OP(pmaxw, EACH(4) o.sw[i] = a.sw[i] > b.sw[i] ? a.sw[i] : b.sw[i];)
OP(pmaxh, EACH(8) o.sh[i] = a.sh[i] > b.sh[i] ? a.sh[i] : b.sh[i];)
OP(pminw, EACH(4) o.sw[i] = a.sw[i] < b.sw[i] ? a.sw[i] : b.sw[i];)
OP(pminh, EACH(8) o.sh[i] = a.sh[i] < b.sh[i] ? a.sh[i] : b.sh[i];)
OP(paddsw, EACH(4) o.sw[i] = (s32)fit((s64)a.sw[i] + b.sw[i], INT32_MIN, INT32_MAX);)
OP(psubsw, EACH(4) o.sw[i] = (s32)fit((s64)a.sw[i] - b.sw[i], INT32_MIN, INT32_MAX);)
OP(paddsh, EACH(8) o.sh[i] = (int16_t)fit((s64)a.sh[i] + b.sh[i], INT16_MIN, INT16_MAX);)
OP(psubsh, EACH(8) o.sh[i] = (int16_t)fit((s64)a.sh[i] - b.sh[i], INT16_MIN, INT16_MAX);)
OP(paddsb, EACH(16) o.sb[i] = (int8_t)fit((s64)a.sb[i] + b.sb[i], INT8_MIN, INT8_MAX);)
OP(psubsb, EACH(16) o.sb[i] = (int8_t)fit((s64)a.sb[i] - b.sb[i], INT8_MIN, INT8_MAX);)
OP(padduw, EACH(4) o.w[i] = (u32)fit((s64)a.w[i] + b.w[i], 0, UINT32_MAX);)
OP(psubuw, EACH(4) o.w[i] = (u32)fit((s64)a.w[i] - b.w[i], 0, UINT32_MAX);)
OP(padduh, EACH(8) o.h[i] = (uint16_t)fit((s64)a.h[i] + b.h[i], 0, UINT16_MAX);)
OP(psubuh, EACH(8) o.h[i] = (uint16_t)fit((s64)a.h[i] - b.h[i], 0, UINT16_MAX);)
OP(paddub, EACH(16) o.b[i] = (uint8_t)fit((s64)a.b[i] + b.b[i], 0, UINT8_MAX);)
OP(psubub, EACH(16) o.b[i] = (uint8_t)fit((s64)a.b[i] - b.b[i], 0, UINT8_MAX);)
OP(pabsw, (void)a; EACH(4) o.sw[i] = (s32)fit(b.sw[i] < 0 ? -(s64)b.sw[i] : b.sw[i], 0, INT32_MAX);)
OP(pabsh, (void)a; EACH(8) o.sh[i] = (int16_t)fit(b.sh[i] < 0 ? -(s64)b.sh[i] : b.sh[i], 0, INT16_MAX);)
OP(padsbh, EACH(8) o.h[i] = (uint16_t)(i < 4 ? a.h[i] - b.h[i] : a.h[i] + b.h[i]);)

OP(pextlw, EACH(4) o.w[i] = i & 1 ? a.w[i/2] : b.w[i/2];)
OP(pextlh, EACH(8) o.h[i] = i & 1 ? a.h[i/2] : b.h[i/2];)
OP(pextlb, EACH(16) o.b[i] = i & 1 ? a.b[i/2] : b.b[i/2];)
OP(pextuw, EACH(4) o.w[i] = i & 1 ? a.w[2+i/2] : b.w[2+i/2];)
OP(pextuh, EACH(8) o.h[i] = i & 1 ? a.h[4+i/2] : b.h[4+i/2];)
OP(pextub, EACH(16) o.b[i] = i & 1 ? a.b[8+i/2] : b.b[8+i/2];)
OP(ppacw, EACH(4) o.w[i] = i < 2 ? b.w[2*i] : a.w[2*i-4];)
OP(ppach, EACH(8) o.h[i] = i < 4 ? b.h[2*i] : a.h[2*i-8];)
OP(ppacb, EACH(16) o.b[i] = i < 8 ? b.b[2*i] : a.b[2*i-16];)
OP(pext5, (void)a; EACH(4) o.w[i] = (b.w[i] & 0x1fu) << 3 | (b.w[i] & 0x3e0u) << 6 | (b.w[i] & 0x7c00u) << 9
    | (b.w[i] & 0x8000u) << 16;)
OP(ppac5, (void)a; EACH(4) o.w[i] = (b.w[i] & 0xf8u) >> 3 | (b.w[i] & 0xf800u) >> 6 | (b.w[i] & 0xf80000u) >> 9
    | (b.w[i] & 0x80000000u) >> 16;)
OP(qfsrv, EACH(16) { u32 k = (u32)i + c->sa; o.b[i] = k < 16 ? b.b[k] : a.b[k-16]; })
OP(pinth, EACH(8) o.h[i] = i & 1 ? a.h[4+i/2] : b.h[i/2];)
OP(pinteh, EACH(8) o.h[i] = i & 1 ? a.h[i-1] : b.h[i];)
OP(pcpyld, (void)i; o.d[0] = b.d[0]; o.d[1] = a.d[0];)
OP(pcpyud, (void)i; o.d[0] = a.d[1]; o.d[1] = b.d[1];)
OP(pcpyh, (void)a; EACH(8) o.h[i] = b.h[i & 4];)
OP(pand, EACH(2) o.d[i] = a.d[i] & b.d[i];)
OP(pxor, EACH(2) o.d[i] = a.d[i] ^ b.d[i];)
OP(por, EACH(2) o.d[i] = a.d[i] | b.d[i];)
OP(pnor, EACH(2) o.d[i] = ~(a.d[i] | b.d[i]);)
OP(pexeh, (void)a; EACH(8) o.h[i] = b.h[i & 1 ? i : i ^ 2];)
OP(prevh, (void)a; EACH(8) o.h[i] = b.h[i ^ 3];)
OP(pexch, (void)a; EACH(8) o.h[i] = b.h[(i & 3) == 1 || (i & 3) == 2 ? i ^ 3 : i];)
OP(pexew, (void)a; EACH(4) o.w[i] = b.w[i & 1 ? i : i ^ 2];)
OP(pexcw, (void)a; EACH(4) o.w[i] = b.w[i == 1 || i == 2 ? i ^ 3 : i];)
OP(prot3w, (void)a; EACH(4) o.w[i] = b.w[i == 3 ? 3 : (i + 1) % 3];)
OP(psllvw, EACH(2) o.d[i] = sx(b.w[2*i] << (a.w[2*i] & 31));)
OP(psrlvw, EACH(2) o.d[i] = sx(b.w[2*i] >> (a.w[2*i] & 31));)
OP(psravw, EACH(2) o.d[i] = (u64)(s64)(b.sw[2*i] >> (a.w[2*i] & 31));)
OP(plzcw, o.d[1] = c->rh[d]; (void)b; EACH(2) {
    u32 x = a.sw[i] < 0 ? ~a.w[i] : a.w[i], n = 0;
    while (n < 31 && !(x & (0x40000000u >> n))) ++n;
    o.w[i] = n;
})

#undef OP
#define HILO(name, ...) void ee_##name(Cpu *c, u32 d, u32 s, u32 t) { \
    Q128 a = ee_get(c,s), b = ee_get(c,t), o, lo, hi; int i; \
    lo.d[0] = c->lo; lo.d[1] = c->lo1; hi.d[0] = c->hi; hi.d[1] = c->hi1; \
    (void)a; (void)b; (void)d; (void)i; (void)o; \
    __VA_ARGS__ \
    c->lo = lo.d[0]; c->lo1 = lo.d[1]; c->hi = hi.d[0]; c->hi1 = hi.d[1]; }
HILO(pmfhi, o = hi; ee_set(c,d,o);)
HILO(pmflo, o = lo; ee_set(c,d,o);)
HILO(pmthi, o = a; hi = o;)
HILO(pmtlo, o = a; lo = o;)

#define PRODUCTS(expr) for (i = 0; i < 2; ++i) { \
    o.d[i] = (expr); lo.d[i] = sx(o.d[i]); hi.d[i] = sx(o.d[i] >> 32); } ee_set(c,d,o);
#define SPROD ((u64)((s64)a.sw[2*i] * b.sw[2*i]))
#define UPROD ((u64)a.w[2*i] * b.w[2*i])
#define PAIR ((u64)hi.w[2*i] << 32 | lo.w[2*i])
HILO(pmultw, PRODUCTS(SPROD))
HILO(pmaddw, PRODUCTS(PAIR + SPROD))
HILO(pmsubw, PRODUCTS(PAIR - SPROD))
HILO(pmultuw, PRODUCTS(UPROD))
HILO(pmadduw, PRODUCTS(PAIR + UPROD))

/* Halfword products 0,1,4,5 go to LO and 2,3,6,7 to HI. */
#define HALVES(op) EACH(8) { u32 p = (u32)(a.sh[i] * b.sh[i]); int k = (i & 1) | (i & 4) >> 1; \
    if (i & 2) hi.w[k] = op(hi.w[k], p); else lo.w[k] = op(lo.w[k], p); } \
    o.w[0] = lo.w[0]; o.w[1] = hi.w[0]; o.w[2] = lo.w[2]; o.w[3] = hi.w[2]; ee_set(c,d,o);
#define OP_SET(x,p) (p)
#define OP_ADD(x,p) ((x) + (p))
#define OP_SUB(x,p) ((x) - (p))
HILO(pmulth, HALVES(OP_SET))
HILO(pmaddh, HALVES(OP_ADD))
HILO(pmsubh, HALVES(OP_SUB))
HILO(pdivbw, o = b; EACH(4) {
    s64 x = a.sw[i], y = o.sh[0];
    lo.w[i] = (u32)(y ? x / y : x < 0 ? 1 : -1);
    hi.w[i] = (u32)(y ? x % y : x);
})

void ee_pdivw(Cpu *c, u32 d, u32 s, u32 t) {
    (void)d;
    ee_div(c,0,0,c->r[s],c->r[t]);
    ee_div(c,1,0,c->rh[s],c->rh[t]);
}
void ee_pdivuw(Cpu *c, u32 d, u32 s, u32 t) {
    (void)d;
    ee_div(c,0,1,c->r[s],c->r[t]);
    ee_div(c,1,1,c->rh[s],c->rh[t]);
}

/* kind 0 left, 2 logical right, 3 arithmetic right, over lanes of 16 or 32 bits. */
void ee_shift(Cpu *c, u32 d, u32 t, u32 n, int kind, int bits) {
    Q128 q = ee_get(c,t);
    int i;
    n &= (u32)bits - 1u;
    if (bits == 32) {
        for (i = 0; i < 4; ++i)
            q.w[i] = kind == 0 ? q.w[i] << n : kind == 2 ? q.w[i] >> n : (u32)(q.sw[i] >> n);
    } else {
        for (i = 0; i < 8; ++i)
            q.h[i] = (uint16_t)(kind == 0 ? q.h[i] << n : kind == 2 ? q.h[i] >> n : q.sh[i] >> n);
    }
    ee_set(c,d,q);
}

static u64 half(u64 v, int shift) { return (u64)fit((s32)(u32)(v >> shift), INT16_MIN, INT16_MAX) & 0xffffu; }

void ee_pmfhl(Cpu *c, u32 d, u32 kind) {
    u64 lo[2], hi[2];
    Q128 o;
    int i;
    lo[0] = c->lo; lo[1] = c->lo1; hi[0] = c->hi; hi[1] = c->hi1;
    for (i = 0; i < 2; ++i) {
        u64 l = lo[i], h = hi[i];
        switch (kind) {
        case 0: o.d[i] = word(l) | h << 32; break;
        case 1: o.d[i] = l >> 32 | (h >> 32) << 32; break;
        case 2: o.d[i] = (u64)fit((s64)(word(l) | h << 32), INT32_MIN, INT32_MAX); break;
        case 3: o.d[i] = (l & 0xffff) | (l >> 32 & 0xffff) << 16 | (h & 0xffff) << 32 | (h >> 32 & 0xffff) << 48; break;
        default: o.d[i] = half(l,0) | half(l,32) << 16 | half(h,0) << 32 | half(h,32) << 48;
        }
    }
    ee_set(c,d,o);
}

void ee_pmthl(Cpu *c, u32 s) {
    const u64 high = ~(u64)UINT32_MAX;
    c->lo = (c->lo & high) | word(c->r[s]);
    c->hi = (c->hi & high) | c->r[s] >> 32;
    c->lo1 = (c->lo1 & high) | word(c->rh[s]);
    c->hi1 = (c->hi1 & high) | c->rh[s] >> 32;
}
