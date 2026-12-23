/* The original Xbox's adapters onto the shared maths library (xbp_math.h). Built only for a game whose game.json lists
 * a function under "native_math". Each body names the library function it stands for; the generator has checked that the
 * game's code there is that function, byte for byte, and that its constants hold the values assumed here. */
#include <stddef.h>
#include "xbp.h"
#include "base.h"
#include "port_math.h"
#include "xbp_math.h"
#include "xbp_inline_mem.h"

u32 xbp_ticks_room(void);
void xbp_ticks_add(u32 n);
u64 xbp_ticks_get(void);
void xbp_ticks_set(u64 v);

u32 xbp_math_why;

static int refuse(u32 why)
{
    xbp_math_why = why;
    return 0;
}

/* n guest bytes in ordinary RAM, or NULL. Such pages map one to one, so guest addresses alone tell overlap. */
static __forceinline u8 *span(u32 a, u32 n)
{
    return xbp_direct_ram(a, n) ? xbp_mem + a : NULL;
}

static __forceinline int apart(u32 a, u32 na, u32 b, u32 nb) { return a + na <= b || b + nb <= a; }

static __forceinline u32 get(const u8 *p)
{
    u32 v;
    memcpy(&v, p, 4);
    return v;
}

static __forceinline void put(u8 *p, u32 v) { memcpy(p, &v, 4); }

/* The state in which the shared routines' arithmetic is the x87's: 53-bit precision, round to nearest, every exception
 * masked, nothing on the x87 stack; the host's own defaults; and no interrupt due within ticks backward jumps. */
static __forceinline int ready(const XbCpu *c, u32 ticks)
{
    if ((c->fcw & 0xf3fu) != 0x23fu) return refuse(NX_FCW);
    if (c->fempty != 0xffu) return refuse(NX_STACK);
    if ((_mm_getcsr() & 0xffc0u) != 0x1f80u) return refuse(NX_HOSTMODE);
    if (ticks && xbp_ticks_room() <= ticks) return refuse(NX_TICKS);
    return 1;
}

static __forceinline PortMathStatus status_in(const XbCpu *c)
{
    PortMathStatus s = {0, 0, 0};
    s.want_inexact = !(c->fsw & XF_PE);
    return s;
}

static __forceinline void status_out(XbCpu *c, const PortMathStatus *s)
{
    c->fsw = (c->fsw & ~XF_C1) | (s->inexact ? XF_PE : 0u) | (s->rounded_up ? XF_C1 : 0u);
}

/* ---- D3DXMatrixMultiply(pOut, pM1, pM2): stdcall, 12 bytes of arguments, returns pOut -------------------------------
 * Three ways through it. pM2 is not pOut: pOut row by row, each row of pM1 loaded before its row is written. pM2 is
 * pOut: column by column. All three the same: pM2 is copied to a local, then row by row. So whole-matrix aliasing gives
 * the true product each time, and a partial overlap does not: that is refused. */
enum { MUL_FRAME = 0x54, MUL_ARGS = 0x10, MUL_TICKS = 15 }; /* bytes under and from the entry esp; 4 * 3 + 3 jumps */

static int d3dx_mat4_mul(XbCpu *c)
{
    const u32 e = c->esp;
    if (!ready(c, MUL_TICKS)) return 0;
    u8 *frame = span(e - MUL_FRAME, MUL_FRAME + MUL_ARGS);
    if (!frame) return refuse(NX_MEMORY);
    u8 *top = frame + MUL_FRAME;
    const u32 out = get(top + 4), m1 = get(top + 8), m2 = get(top + 12);
    u8 *po = span(out, 64), *p1 = span(m1, 64), *p2 = span(m2, 64);
    if (!po || !p1 || !p2) return refuse(NX_MEMORY);
    if ((m1 != out && !apart(m1, 64, out, 64)) || (m2 != out && !apart(m2, 64, out, 64)) ||
        !apart(out, 64, e - MUL_FRAME, MUL_FRAME + MUL_ARGS) || !apart(m1, 64, e - MUL_FRAME, MUL_FRAME + MUL_ARGS) ||
        !apart(m2, 64, e - MUL_FRAME, MUL_FRAME + MUL_ARGS))
        return refuse(NX_RANGE);
    const int square = m1 == out && m2 == out, by_column = m2 == out && !square;
    if (square && c->df) return refuse(NX_RANGE); /* its copy would run downwards */

    float a[16], b[16], r[16];
    memcpy(a, p1, sizeof a);
    memcpy(b, p2, sizeof b);
    PortMathStatus s = status_in(c);
    if (port_mat4_mul(r, a, b, PORT_SUM4_PAIRS, &s) != PORT_MATH_OK) return refuse(NX_OPERAND);

    memcpy(po, r, sizeof r);
    put(top - 0x04, c->ebp);
    put(top - 0x48, c->ebx);
    put(top - 0x4c, c->esi);
    put(top - 0x50, c->edi);
    if (square) {
        memcpy(top - 0x44, b, sizeof b);
        put(top - 0x54, 0x10u);
        put(top + 12, e - 0x44u);
    }
    c->eax = out;
    c->ecx = by_column ? m1 : m1 + 0x40u;
    c->edx = square ? e - 0x44u : m2;
    c->esp = e + 16u;
    /* The last inc reaches zero and leaves the carry alone: a column's add of 4 set it, or the compare of pM2 and pOut */
    c->zf = c->pf = c->af = 1u;
    c->sf = c->of = 0u;
    c->cf = by_column ? 1u : (u32)(m2 < out);
    status_out(c, &s);
    xbp_ticks_add(MUL_TICKS);
    return 1;
}

static void d3dx_mat4_mul_writes(const XbCpu *c, XbpMathSpan s[XBP_MATH_SPANS])
{
    s[0].addr = c->esp - MUL_FRAME, s[0].size = MUL_FRAME + MUL_ARGS;
    s[1].addr = rd32(c->esp + 4u), s[1].size = 64u;
}

const XbpMathRoutine xbp_math_d3dx_mat4_mul = {d3dx_mat4_mul, d3dx_mat4_mul_writes};

/* ---- D3DXMatrixRotationQuaternion(pOut, pQ), and XGMatrixRotationQuaternion: stdcall, 8 bytes, returns pOut ---------
 * pQ is read in full before pOut is written, so they may overlap in any way. */
enum { QUAT_FRAME = 0x14, QUAT_ARGS = 0x0c };

static int d3dx_mat4_from_quat(XbCpu *c)
{
    const u32 e = c->esp;
    if (!ready(c, 0u)) return 0;
    u8 *frame = span(e - QUAT_FRAME, QUAT_FRAME + QUAT_ARGS);
    if (!frame) return refuse(NX_MEMORY);
    u8 *top = frame + QUAT_FRAME;
    const u32 out = get(top + 4), quat = get(top + 8);
    u8 *po = span(out, 64), *pq = span(quat, 16);
    if (!po || !pq) return refuse(NX_MEMORY);
    if (!apart(out, 64, e - QUAT_FRAME, QUAT_FRAME + QUAT_ARGS) ||
        !apart(quat, 16, e - QUAT_FRAME, QUAT_FRAME + QUAT_ARGS))
        return refuse(NX_RANGE);

    float q[4], r[16];
    PortQuatTerms v;
    memcpy(q, pq, sizeof q);
    PortMathStatus s = status_in(c);
    if (port_mat4_from_quat(r, q, &v, &s) != PORT_MATH_OK) return refuse(NX_OPERAND);

    memcpy(po, r, sizeof r);
    put(top - 0x14, xbp_nm_bits(v.xx));
    put(top - 0x10, xbp_nm_bits(v.yy));
    put(top - 0x0c, xbp_nm_bits(v.xz));
    put(top - 0x08, xbp_nm_bits(v.xy));
    put(top - 0x04, c->ebp);
    put(top + 0x04, xbp_nm_bits(v.one_less_xx)); /* it reuses its argument slots as locals */
    put(top + 0x08, xbp_nm_bits(v.yz));
    c->eax = out;
    c->esp = e + 12u;
    /* The flags of its one integer operation: sub esp, 0x10. */
    const u32 x = e - 4u, y = 0x10u, d = x - y;
    c->cf = (u32)(x < y);
    c->of = (((x ^ y) & (x ^ d)) >> 31) & 1u;
    c->af = ((x ^ y ^ d) >> 4) & 1u;
    c->zf = (u32)(d == 0);
    c->sf = (d >> 31) & 1u;
    c->pf = xb_par(d);
    status_out(c, &s);
    return 1;
}

static void d3dx_mat4_from_quat_writes(const XbCpu *c, XbpMathSpan s[XBP_MATH_SPANS])
{
    s[0].addr = c->esp - QUAT_FRAME, s[0].size = QUAT_FRAME + QUAT_ARGS;
    s[1].addr = rd32(c->esp + 4u), s[1].size = 64u;
}

const XbpMathRoutine xbp_math_d3dx_mat4_from_quat = {d3dx_mat4_from_quat, d3dx_mat4_from_quat_writes};

/* ---- the check ------------------------------------------------------------------------------------------------------ */
/* The XbCpu words compared, in the order a difference numbers them from 0x100. */
static const size_t WORDS[] = {
    offsetof(XbCpu, eax), offsetof(XbCpu, ecx), offsetof(XbCpu, edx), offsetof(XbCpu, ebx), offsetof(XbCpu, esp),
    offsetof(XbCpu, ebp), offsetof(XbCpu, esi), offsetof(XbCpu, edi), offsetof(XbCpu, cf), offsetof(XbCpu, pf),
    offsetof(XbCpu, af), offsetof(XbCpu, zf), offsetof(XbCpu, sf), offsetof(XbCpu, of), offsetof(XbCpu, df),
    offsetof(XbCpu, fcw), offsetof(XbCpu, fsw), offsetof(XbCpu, ftop), offsetof(XbCpu, fempty)};

void xbp_math_check(XbpNmStat *m, XbCpu *c, const XbpMathRoutine *r, void (*tx)(XbCpu *c))
{
    XbpMathSpan s[XBP_MATH_SPANS];
    u8 *at[XBP_MATH_SPANS], before[XBP_MATH_SPANS][XBP_MATH_BYTES], native[XBP_MATH_SPANS][XBP_MATH_BYTES];
    XbCpu n = *c;
    const u64 ticks = xbp_ticks_get();
    r->writes(c, s);
    for (u32 i = 0; i < XBP_MATH_SPANS; i++) {
        at[i] = s[i].size <= XBP_MATH_BYTES ? span(s[i].addr, s[i].size) : NULL;
        if (!at[i]) {
            m->s.why[NX_MEMORY]++;
            tx(c);
            return;
        }
        memcpy(before[i], at[i], s[i].size);
    }
    if (!r->body(&n)) {
        m->s.why[xbp_math_why]++;
        tx(c);
        return;
    }
    const u64 native_ticks = xbp_ticks_get() - ticks;
    for (u32 i = 0; i < XBP_MATH_SPANS; i++) memcpy(native[i], at[i], s[i].size);
    for (u32 i = 0; i < XBP_MATH_SPANS; i++) memcpy(at[i], before[i], s[i].size);
    xbp_ticks_set(ticks);

    tx(c);

    for (u32 i = 0; i < XBP_MATH_SPANS; i++)
        for (u32 o = 0; o < s[i].size; o += 4u) xbp_nm_cmp(m, s[i].addr + o, get(at[i] + o), get(native[i] + o));
    for (u32 i = 0; i < sizeof WORDS / sizeof WORDS[0]; i++)
        xbp_nm_cmp(m, 0x100u + i, get((const u8 *)c + WORDS[i]), get((const u8 *)&n + WORDS[i]));
    xbp_nm_cmp(m, 0x1ffu, (u32)(xbp_ticks_get() - ticks), (u32)native_ticks);
    xbp_nm_checked(m);
}
