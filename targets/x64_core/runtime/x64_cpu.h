/* Guest addresses are always 64-bit. The host map validates the entire access
   and must stop on failure. No guest value is ever cast to a host pointer. */
#ifndef X64_CPU_H
#define X64_CPU_H
#include "../../x86_core/runtime/xb_rt.h"
#include "../../x86_core/runtime/xb_mmx.h"
#include <intrin.h>
#include <immintrin.h>
#include <stdlib.h>

/* clang-cl does not imply AES-NI or PCLMULQDQ from /arch:AVX2. */
#ifdef __clang__
#define X64_TARGET(features) __attribute__((target(features)))
#else
#define X64_TARGET(features)
#endif

typedef union X64Vector {
    u8 b[64];
    u16 w[32];
    u32 d[16];
    u64 q[8];
    __m128i xmm;
    __m256i wide;
} X64Vector;

typedef struct X64Cpu X64Cpu;
struct X64Cpu {
    union {
        struct {
            u64 rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi;
            u64 r8, r9, r10, r11, r12, r13, r14, r15;
        };
        u64 r[16];
    };
    u64 rip, gs_base, fs_base;
    u64 tsc, rng; /* replayable virtual instructions, never host entropy */
    u32 flags, trap; /* zero or guest exception vector + 1 */
    /* The vector names share storage. Legacy XMM writes preserve bytes 16..63. */
    union { X64Vector ymm[32], zmm[32]; };
    u64 k[8];
    XbCpu fp;           /* shared mxcsr and exact 80-bit stack kernels */
    u64 fip, fdp;       /* last environment supplied by FXRSTOR */
    u32 fop;
    void *context;
    u8 *(*map)(X64Cpu *, u64, u32, int);
    void (*dispatch)(X64Cpu *);
    void (*tick)(X64Cpu *);
};

static inline void x64_init(X64Cpu *c)
{
    memset(c, 0, sizeof *c);
    c->fp.mxcsr = 0x1f80;
    c->fp.fcw = 0x37f;
    c->fp.fempty = 255;
    c->flags = 2;
}

#if defined(X64_SCALAR_MAP) && defined(_MSC_VER)
#define X64_MEM_INLINE static __forceinline
#else
#define X64_MEM_INLINE static inline
#endif
#ifdef X64_SCALAR_MAP
X64_MEM_INLINE u8 *X64_SCALAR_MAP(X64Cpu *, u64, u32, int);
#else
#define X64_SCALAR_MAP(c,a,n,wr) ((c)->map((c),(a),(n),(wr)))
#endif

X64_MEM_INLINE u64 xread(X64Cpu *c, u64 a, u32 n)
{
    u64 v = 0;
    if (!n || n > 8) abort();
    memcpy(&v, X64_SCALAR_MAP(c, a, n, 0), n);
    return v;
}

X64_MEM_INLINE void xwrite(X64Cpu *c, u64 a, u32 n, u64 v)
{
    if (!n || n > 8) abort();
    memcpy(X64_SCALAR_MAP(c, a, n, 1), &v, n);
}

/* Valid only within a preflighted, callback-free region. The target supplies
   x64_window when enabling the arena specialization in the emitter. */
#ifdef _MSC_VER
#define X64_RESTRICT __restrict
#else
#define X64_RESTRICT restrict
#endif
typedef struct X64Window {
    u8 *ram,*dirty;
    u64 origin,length;
} X64Window;

X64_MEM_INLINE u64 xram_read(const u8 *X64_RESTRICT p, u32 n)
{
    if(n==4){u32 word;memcpy(&word,p,4);return word;}
    u64 v=0;
    memcpy(&v,p,n);
    return v;
}

X64_MEM_INLINE void xram_write(u8 *X64_RESTRICT p, u32 n, u64 v)
{
    memcpy(p,&v,n);
}

static inline void xput(u64 *r, u32 w, u32 shift, u64 v)
{
    u64 mask = xb_lmask(w);
    *r = (w < 32 ? *r & ~(mask << shift) : 0) | ((v & mask) << shift);
}

static inline void xpush(X64Cpu *c, u64 v, u32 n)
{
    c->rsp -= n;
    xwrite(c, c->rsp, n, v);
}

static inline u64 xpop(X64Cpu *c, u32 n)
{
    u64 v = xread(c, c->rsp, n);
    c->rsp += n;
    return v;
}

static inline void xcall(X64Cpu *c, u64 target, u64 ret)
{
    xpush(c, ret, 8);
    c->rip = target;
    c->dispatch(c);
    if (!c->trap && c->rip != ret) abort();
}

enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048, STATUS = 0x8d5 };
enum { X_ADD, X_ADC, X_SUB, X_SBB, X_AND, X_OR, X_XOR, X_INC, X_DEC,
       X_NEG, X_NOT, X_XCHG, X_CMPXCHG, X_XADD, X_SHL, X_SHR, X_SAR,
       X_ROL, X_ROR, X_ROLI, X_RORI, X_BT, X_BTS, X_BTR, X_BTC };

static inline void xflags(X64Cpu *c, u32 mask, u32 flags)
{
    c->flags = (c->flags & ~mask) | (flags & mask);
}

static inline u32 xszp(u64 v, u32 w)
{
    u32 p = (u8)v;
    p ^= p >> 4;
    return ((0x9669u >> (p & 15)) & 1) * PF | (!v ? ZF : 0) | ((v >> (w-1)) ? SF : 0);
}

static inline int xcond(const X64Cpu *c, unsigned cc)
{
    u32 f = c->flags;
    int less = !!(f & SF) != !!(f & OF), v;
    switch (cc >> 1) {
    case 0: v = !!(f & OF); break;
    case 1: v = !!(f & CF); break;
    case 2: v = !!(f & ZF); break;
    case 3: v = !!(f & (CF|ZF)); break;
    case 4: v = !!(f & SF); break;
    case 5: v = !!(f & PF); break;
    case 6: v = less; break;
    default: v = less || (f & ZF); break;
    }
    return v ^ (int)(cc & 1);
}

static inline u64 xshift(X64Cpu *c, u32 op, u32 w, u64 a, u64 b)
{
    u32 n = (u32)b & (w == 64 ? 63u : 31u);
    u64 m = xb_lmask(w), v = a, sign = 1ull << (w-1);
    if (!n) return a;
    /* For undefined multi-bit OF use the Intel P-core result: the
       first bit step, except immediate ROL/ROR which retain old OF. */
    if (op >= X_ROL) {
        int left = op == X_ROL || op == X_ROLI;
        u32 r = (left ? n : w - n % w) % w;
        if (r) v = ((a << r) | (a >> (w-r))) & m;
        u32 cf = left ? (u32)(v & 1) : (u32)(v >> (w-1));
        u64 next = left ? a << 1 : a << (w-1);
        xflags(c, op >= X_ROLI ? CF : CF|OF, cf | (((a ^ next) & sign) ? OF : 0));
    } else {
        u32 cf = 0;
        if (op == X_SHL) {
            if (n <= w) cf = (u32)((a >> (w-n)) & 1);
            v = (a << n) & m;
        } else {
            u64 src = op == X_SAR ? (u64)xb_lsx(a, w) : a;
            cf = (u32)((src >> (n-1)) & 1);
            v = (op == X_SAR ? (u64)((s64)src >> n) : src >> n) & m;
        }
        u64 next = op == X_SHL ? a << 1 : op == X_SAR ? a : 0;
        xflags(c, STATUS, xszp(v, w) | cf | (((a ^ next) & sign) ? OF : 0));
    }
    return v;
}

static inline u64 xalu_live(X64Cpu *c, u32 op, u32 w, u64 a, u64 b, u32 mask)
{
    u64 m = xb_lmask(w), sign = 1ull << (w-1);
    u64 v, carry = (op == X_ADC || op == X_SBB) ? c->flags & CF : 0;
    u32 f = 0;
    a &= m;
    if (op >= X_BT) {
        u64 bit = 1ull << (b & (w-1));
        xflags(c, CF, (a & bit) ? CF : 0);
        return op == X_BTS ? a | bit : op == X_BTR ? a & ~bit : op == X_BTC ? a ^ bit : a;
    }
    if (op >= X_SHL) return xshift(c, op, w, a, b);
    b &= m;
    if (op == X_NOT) return ~a & m;
    if (op == X_XCHG) return b;
    if (op == X_CMPXCHG) {
        xalu_live(c, X_SUB, w, c->rax, a, STATUS);
        return (c->flags & ZF) ? b : a;
    }
    if (op == X_INC || op == X_DEC) { b = 1; mask &= ~CF; }
    if (op == X_NEG) { b = a; a = 0; }
    if (op == X_AND || op == X_OR || op == X_XOR) {
        v = op == X_AND ? a & b : op == X_OR ? a | b : a ^ b;
    } else {
        int sub = op == X_SUB || op == X_SBB || op == X_DEC || op == X_NEG;
        v = (sub ? a-b-carry : a+b+carry) & m;
        if ((mask & CF) && (sub ? (a < b || (carry && a == b)) : (v < a || (carry && v == a)))) f |= CF;
        if ((mask & OF) && ((sub ? a ^ b : ~(a ^ b)) & (a ^ v) & sign)) f |= OF;
        f |= (u32)(a ^ b ^ v) & mask & AF;
    }
    if (mask & (SF|ZF|PF)) f |= xszp(v, w);
    xflags(c, mask, f);
    return v;
}

static inline u64 xalu(X64Cpu *c, u32 op, u32 w, u64 a, u64 b)
{
    return xalu_live(c, op, w, a, b, STATUS);
}

/* LOCK and implicit memory XCHG. Retry with original flags after a lost CAS. */
static inline u64 xcas(u8 *p, u32 n, u64 v, u64 old)
{
    switch (n) {
    case 1: return (u8)_InterlockedCompareExchange8((volatile char *)p, (char)v, (char)old);
    case 2: return (u16)_InterlockedCompareExchange16((volatile short *)p, (short)v, (short)old);
    case 4: return (u32)_InterlockedCompareExchange((volatile long *)p, (long)v, (long)old);
    case 8: return (u64)_InterlockedCompareExchange64((volatile s64 *)p, (s64)v, (s64)old);
    default: abort();
    }
}

static inline u64 xlocked_ptr(X64Cpu *c, u32 op, u32 w, u8 *p, u64 b)
{
    u32 saved = c->flags;
    u64 old = xcas(p, w/8, 0, 0);
    for (;;) {
        c->flags = saved;
        u64 v = xalu(c, op, w, old, b);
        u64 seen = xcas(p, w/8, v, old);
        if (old == seen) return old;
        old = seen;
    }
}

static inline u64 xlocked(X64Cpu *c, u32 op, u32 w, u64 addr, u64 b)
{
    return xlocked_ptr(c, op, w, c->map(c, addr, w/8, 1), b);
}

#include "x64_wide.h"
#include "x64_fp.h"
#include "x64_bits.h"
#include "x64_state.h"
#include "x64_sha.h"
#include "x64_evex.h"
#include "x64_frame.h"
#endif
