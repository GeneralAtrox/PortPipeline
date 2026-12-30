/* Whole XG maths answers for xbp_math_profile. No guest writes before
 * all checks pass. Host exceptions other than precision in x87 arithmetic
 * require the original (wider exponent, NaN ordering and exception flags). */
#include "xbp_xg.h"
#include "xbp_direct_call.h"
#include "xbp_inline_mem.h"
#include "xbp_inline_x87.h"
#include "xb_sse.h"

u32 xbp_ticks_room(void);
void xbp_ticks_add(u32 n);

static int decline(u32 why) { xbp_math_why = why; return 0; }
static u8 *ram(u32 a, u32 n)
{
    return xbp_direct_ram(a,n) ? xbp_mem + XBP_OFFSET(a) : NULL;
}

/* Check the full guest page first. Only host access and overlap use the
 * physical offset. The original pointer bits still affect flags and results. */
static int separate(u32 a, u32 n, u32 b, u32 m)
{
    a = XBP_OFFSET(a), b = XBP_OFFSET(b);
    return a+n <= b || b+m <= a;
}
static void store(u32 a, const void *data, u32 n)
{
    xbp_dirty(xbp_mem+XBP_OFFSET(a), n);
    memcpy(xbp_mem+XBP_OFFSET(a), data, n);
}

/* Only bypass ordinary translations. Preserve the same call order, ring,
 * stack and coverage as XBP_DIRECT_CALL. In check mode the oracle owns them. */
static int ordinary(u32 a, u32 *index)
{
    if (!a) return 1;
#if defined(XBP_LOAD_SURFACE) && XBP_LOAD_SURFACE
    if (a == XBP_LOAD_SURFACE) return 0;
#endif
    const XbpFn *f = xbp_find_fn(a);
    if (!f || !f->fn || f->role) return 0;
    *index = (u32)(f - xbp_fn_table);
    return 1;
}

/* One cache per generated instance. Code overlays and native replacements
 * produce a new executable with a new const table. No guest pointers,
 * hook decisions, counters or state-load data are cached. */
static int bind_calls(const XbpXg *x)
{
    XbpXgCalls *i = x->calls;
    if (!ordinary(x->length,&i->length) || !ordinary(x->epsilon,&i->epsilon) ||
        !ordinary(x->scale,&i->scale) || !ordinary(x->scale_local,&i->scale_local) ||
        !ordinary(x->divide,&i->divide) || !ordinary(x->divide_local,&i->divide_local) ||
        !ordinary(x->ctor,&i->ctor) || !ordinary(x->tail,&i->tail) ||
        !ordinary(x->finite,&i->finite)) return 0;
    i->ready = 1;
    return 1;
}

static void record(XbCpu *c, u32 i, u32 a)
{
    int tr = xbp_call_enter(c, i, a);
    xbp_call_leave(c, a, tr);
}

static void subtract(XbCpu *c, u32 a, u32 b)
{
    u32 d = a-b;
    c->cf = a < b, c->zf = !d, c->sf = d >> 31, c->pf = xb_par(d);
    c->af = ((a ^ b ^ d) >> 4) & 1u;
    c->of = ((a ^ b) & (a ^ d)) >> 31;
}

static void test_bool(XbCpu *c, u32 v)
{
    c->cf = c->of = c->sf = 0;
    c->zf = c->pf = !v;
}

typedef struct XgInverse {
    float frame[21], arg, det, out[16];
    double slot[8];
} XgInverse;

#define T float
#define XG_INVERT invert24
#include "xbp_xg_inverse.h"
#undef XG_INVERT
#undef T
#define T double
#define XG_INVERT invert53
#include "xbp_xg_inverse.h"
#undef XG_INVERT
#undef T

void xbp_xg_inverse_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp - 100, s[0].size = 116;
    s[1].addr = rd32(c->esp+4), s[1].size = 64;
    s[2].addr = rd32(c->esp+8), s[2].size = s[2].addr ? 4 : 0;
}

static int inverse(XbCpu *c, const XbpXg *x, int publish)
{
    u32 sp = c->esp;
    if (!ram(sp-100, 116)) return decline(NX_MEMORY);
    u32 out = rd32(sp+4), det = rd32(sp+8), src = rd32(sp+12);
    if (!ram(src,64) || !ram(out,64) || (det && !ram(det,4))) return decline(NX_MEMORY);
    if (!separate(src,64,sp-100,116) || !separate(out,64,sp-100,116) ||
        !separate(det,4,sp-100,116)) return decline(NX_RANGE);

    XgInverse r;
    float in[16];
    memcpy(in, xbp_mem+XBP_OFFSET(src), 64);
    for (int i = 0; i < 16; ++i)
        if (!ml_f32_plain(xbp_nm_bits(in[i]))) return decline(NX_OPERAND);
    u32 csr = _mm_getcsr();
    _mm_setcsr(csr & ~63u);
    if (c->fcw & 0x200) invert53(in, &r, det != 0);
    else invert24(in, &r, det != 0);
    u32 flags = _mm_getcsr();
    _mm_setcsr(csr);
    if (flags & 31u) return decline(NX_HOSTFLAG);
    for (int i = 0; i < 16; ++i)
        if (!ml_f32_plain(xbp_nm_bits(r.out[i]))) return decline(NX_OPERAND);
    if (!ml_f32_plain(xbp_nm_bits(r.frame[19]))) return decline(NX_OPERAND);

    /* The original has consumed the input before either external write.
     * The determinant may overlap the output, and is written first. */
    if (det) store(det, &r.det, 4);
    store(sp-88, r.frame, 84);
    wr32(sp-4, c->ebp);
    wr32(sp+12, xbp_nm_bits(r.arg));
    double reciprocal = r.frame[19];
    store(sp-96, &reciprocal, 8);
    wr32(sp-100, x->pc+760);
    store(out, r.out, 64);
    for (u32 j = 0; j < 8; ++j) c->st[(c->ftop-1-j)&7] = xbp_nm_80(r.slot[j]);
    c->fsw = (c->fsw & ~XF_C1) | (flags & XF_PE);
    c->ecx = rd32(sp-92);
    c->eax = out, c->esp += 16;
    c->af = 0;
    test_bool(c, 1);
    if (publish) record(c, x->calls->finite, x->finite);
    return 1;
}

void xbp_xg_multiply_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = rd32(c->esp+4), s[0].size = 64;
}

static __m128 vector(u32 a)
{
    __m128 v;
    memcpy(&v, xbp_mem+XBP_OFFSET(a), 16);
    return v;
}

static int finite4(__m128 v)
{
    __m128i exp = _mm_set1_epi32(0x7f800000);
    return !_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(v), exp), exp));
}

static int multiply(XbCpu *c)
{
    u32 sp = c->esp;
    if (!ram(sp,16)) return decline(NX_MEMORY);
    u32 dst = rd32(sp+4), a = rd32(sp+8), b = rd32(sp+12);
    if (!ram(a,64) || !ram(b,64) || !ram(dst,64)) return decline(NX_MEMORY);
    if (!separate(dst,64,sp,16)) return decline(NX_RANGE);
    __m128 m[4], rows[4], z, w;
    for (u32 j = 0; j < 4; ++j) m[j] = vector(b+j*16);
    for (u32 j = 0; j < 4; ++j) {
        __m128 v = vector(a+j*16);
        __m128 p = _mm_mul_ps(_mm_shuffle_ps(v,v,0), m[0]);
        __m128 q = _mm_mul_ps(_mm_shuffle_ps(v,v,85), m[1]);
        z = _mm_mul_ps(_mm_shuffle_ps(v,v,170), m[2]);
        w = _mm_mul_ps(_mm_shuffle_ps(v,v,255), m[3]);
        rows[j] = _mm_add_ps(_mm_add_ps(_mm_add_ps(p,q),z),w);
        /* NaNs and infinities propagate to the final row. Defer to the
         * scalar oracle for payload priority and invalid operations. */
        if (!finite4(rows[j])) return decline(NX_OPERAND);
    }
    store(dst, rows, 64);
    memcpy(c->xmm[0], &z, 16);
    memcpy(c->xmm[1], &w, 16);
    memcpy(c->xmm[2], rows, 64);
    c->eax = c->ecx = dst, c->esp += 16;
    return 1;
}

static int transpose(XbCpu *c)
{
    if (!ram(c->esp,12)) return decline(NX_MEMORY);
    u32 out = rd32(c->esp+4), src = rd32(c->esp+8);
    if (!ram(out,64) || !ram(src,64)) return decline(NX_MEMORY);
    __m128 a = vector(src), b = vector(src+16), d = vector(src+32), e = vector(src+48);
    __m128 x[6] = {_mm_unpacklo_ps(a,b), _mm_unpackhi_ps(a,b), b,
                   _mm_unpacklo_ps(d,e), _mm_unpackhi_ps(d,e), e};
    __m128 rows[4] = {_mm_movelh_ps(x[0],x[3]), _mm_movehl_ps(x[3],x[0]),
                      _mm_movelh_ps(x[1],x[4]), _mm_movehl_ps(x[4],x[1])};
    store(out,rows,64);
    memcpy(c->xmm,x,sizeof x);
    c->ecx = src, c->eax = out, c->esp += 12;
    return 1;
}

#include "xbp_xg_vector.h"

void xbp_xg_ctor_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->ecx, s[0].size = 12;
}

static int construct(XbCpu *c, const XbpXg *x, int publish)
{
    u32 dst = c->ecx, sp = c->esp;
    if (x->tail && (xbp_call_slow_mask || xbp_hook_count || xbp_depth >= 20000u ||
                    (!x->calls->ready && !bind_calls(x)))) return decline(NX_RANGE);
    if (!ram(sp,16) || !ram(dst,12) || !separate(sp,16,dst,12)) return decline(NX_MEMORY);
    c->eax = dst;
    c->ecx = rd32(sp+12);
    store(dst,xbp_mem+XBP_OFFSET(sp+4),12);
    if (publish && x->tail) record(c,x->calls->tail,x->tail);
    c->esp += 16;
    return 1;
}

void xbp_xg_rotation_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp-20, s[0].size = 20;
    s[1].addr = rd32(c->esp+4), s[1].size = 64;
}

/* Keep the port's FSINCOS and its two rounded spills. The rest is just
 * copying those words, changing one sign and loading exact zero/one.
 * Y uses a third physical slot. X and Z leave -sin in the second. */
static int rotation(XbCpu *c, u32 kind)
{
    u32 sp = c->esp;
    if (!ram(sp-20,32)) return decline(NX_MEMORY);
    u32 dst = rd32(sp+4), angle = rd32(sp+8);
    if (!ram(dst,64) || !separate(dst,64,sp-20,32)) return decline(NX_MEMORY);
    if (!ml_f32_plain(angle) || (angle & 0x7fffffff) >= 0x5f000000) return decline(NX_OPERAND);
    xb_fld32(c,angle);
    xb_ftrans(c,0xfb);
    u32 co = pop32(c), sn = pop32(c), neg = sn ^ 0x80000000u;
    /* Both spills are loaded back by FLD, which marks denormal inputs. */
    if (!ml_f32_plain(co) || !ml_f32_plain(sn)) c->fsw |= XF_DE;
    u32 y = kind == XG_ROTY, one = 0x3f800000;
    u32 frame[] = {sp-(y ? 12 : 8), sp-(y ? 8 : 12), y ? sn : co, y ? co : sn, c->ebp};
    store(sp-20,frame,sizeof frame);
    u32 m[16] = {0};
    m[15] = one;
    if (y) {
        m[0] = m[10] = co, m[5] = one, m[2] = neg, m[8] = sn;
        c->st[(c->ftop-3)&7] = xbp_nm_80(0);
        c->st[(c->ftop-2)&7] = xbp_nm_80(0);
    } else {
        u32 i = kind == XG_ROTX ? 5u : 0u;
        m[i] = m[i+5] = co, m[i+1] = sn, m[i+4] = neg, m[10-2*i] = one;
        c->ecx = sn;
        c->st[(c->ftop-2)&7] = xbp_nm_80(xb_f(neg));
    }
    store(dst,m,sizeof m);
    c->st[(c->ftop-1)&7] = xbp_nm_80(1);
    c->fsw &= ~XF_C1;
    subtract(c,sp-4,16);
    c->edx = frame[1], c->eax = dst, c->esp += 12;
    return 1;
}

int xbp_xg_run(XbCpu *c, const XbpXg *x, int publish)
{
    if (x->kind == XG_CTOR) return construct(c,x,publish);
    if ((_mm_getcsr() & 0xffc0u) != 0x1f80u) return decline(NX_HOSTMODE);
    if (x->kind == XG_MULTIPLY) return multiply(c);
    if (x->kind == XG_TRANSPOSE) return transpose(c);
    if ((c->fcw & 0xd3fu) != 0x3fu) return decline(NX_FCW);
    if (c->fempty != 255) return decline(NX_STACK);
    if (x->kind >= XG_ROTX && x->kind <= XG_ROTZ) return rotation(c,x->kind);
    if (x->kind == XG_EPSILON) return epsilon(c, x);
    if (xbp_call_slow_mask || xbp_hook_count || xbp_depth > 19997u) return decline(NX_RANGE);
    if (!x->calls->ready && !bind_calls(x)) return decline(NX_RANGE);
    if (x->kind == XG_INVERSE) return inverse(c, x, publish);
    return vectors(c, x, publish);
}
