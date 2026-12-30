/* Unsigned halves for the full dividend and product, including INT64_MIN. */
#ifndef X64_WIDE_H
#define X64_WIDE_H

static inline u64 xmul(X64Cpu *c, u32 w, u64 a, u64 b, int sign, int full)
{
    u64 m = xb_lmask(w), hi, lo;
    a &= m;
    b &= m;
    lo = _umul128(a, b, &hi);
    if (w < 64) hi = lo >> w;
    lo &= m;
    if (sign) {
        if (a >> (w-1)) hi -= b;
        if (b >> (w-1)) hi -= a;
    }
    hi &= m;
    xflags(c, CF|OF, hi == ((sign && (lo >> (w-1))) ? m : 0) ? 0 : CF|OF);
    if (full) {
        if (w == 8) xput(&c->rax, 16, 0, lo | (hi << 8));
        else {
            xput(&c->rax, w, 0, lo);
            xput(&c->rdx, w, 0, hi);
        }
    }
    return lo;
}

/* Failure raises #DE at the instruction, before either register changes. */
static inline int xdiv(X64Cpu *c, u32 w, u64 divisor, int sign)
{
    u64 m = xb_lmask(w), top = 1ull << (w-1);
    u64 hi = (w == 8 ? c->rax >> 8 : c->rdx) & m, lo = c->rax & m;
    u64 q, r, d = divisor & m;
    int neg = sign && (hi & top), negd = sign && (d & top);
    if (neg) {
        lo = (0ull-lo) & m;
        hi = (~hi + (lo == 0)) & m;
    }
    if (negd) d = (0ull-d) & m;
    if (hi >= d) return 0;
    if (w == 64) {
        /* hi < d, so the hardware quotient always fits. */
#ifdef __clang__
        __asm__("divq %4":"=a"(q),"=d"(r):"0"(lo),"1"(hi),"r"(d):"cc");
#else
        q = _udiv128(hi, lo, d, &r);
#endif
    } else {
        u64 v = (hi << w) | lo;
        q = v / d;
        r = v % d;
    }
    if (sign && q > top - (neg == negd)) return 0;
    if (neg != negd) q = (0ull-q) & m;
    if (neg) r = (0ull-r) & m;
    if (w == 8) xput(&c->rax, 16, 0, q | (r << 8));
    else {
        xput(&c->rax, w, 0, q);
        xput(&c->rdx, w, 0, r);
    }
    return 1;
}

static inline u64 xscan(X64Cpu *c, u64 v, int reverse)
{
    unsigned long pos;
    xflags(c, ZF, v ? 0 : ZF);
    if (!v) return 0;
    if (reverse) _BitScanReverse64(&pos, v);
    else _BitScanForward64(&pos, v);
    return pos;
}
#endif
