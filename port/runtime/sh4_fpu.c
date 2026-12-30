/* sh4_fpu.h's state, and the out-of-line half of its helpers. */
#include <string.h>
#include <emmintrin.h>
#include "port.h"
#include "platform.h" /* the guest's state: it goes back with a rewind, MXCSR with each fiber's stack (coro.c) */
#include "sh4_fpu.h"

u32 port_sh4_mode;
u32 g_sh4_rm_rz;               /* a process starts rounding to nearest */
u32 port_sh4_xf_stale = 1u;
__m128d port_sh4_xf_wide[8];

void port_sh4_xf_widen(void)
{
    for (int j = 0; j < 4; j++) {
        __m128 c = _mm_loadu_ps((const float *)(port_sh4_xf + 4 * j));
        port_sh4_xf_wide[2 * j] = _mm_cvtps_pd(c);
        port_sh4_xf_wide[2 * j + 1] = _mm_cvtps_pd(_mm_movehl_ps(c, c));
    }
    port_sh4_xf_stale = 0u;
}

void port_sh4_fpu_resync(void)
{
    g_sh4_rm_rz = (_mm_getcsr() & 0x6000u) != 0u; /* sh4_fmac tests the same */
    port_sh4_xf_stale = 1u;
}

u32 port_sh4_fmac_rn(f32 fr0, f32 frm, f32 frn)
{
    f32 r = sh4_fmac(fr0, frm, frn); /* sh4_rt.c: never a signalling NaN, so the x87 return keeps its bits */
    u32 u;
    memcpy(&u, &r, 4);
    return u;
}

#pragma optimize("", off) /* each operation in the order written, operands included */
static u32 inner(const f32 *a, u32 step, const f32 *b) /* tc_fpu.c's sh4_fipr */
{
    __m128d t = _mm_setzero_pd(), z = _mm_setzero_pd();
    u32 u;
    f32 r;
    for (u32 i = 0; i < 4u; i++) {
        __m128d p = _mm_mul_sd(_mm_cvtss_sd(z, _mm_load_ss(a + i * step)), _mm_cvtss_sd(z, _mm_load_ss(b + i)));
        t = i ? _mm_add_sd(t, p) : p;
    }
    _mm_store_ss(&r, _mm_cvtsd_ss(_mm_setzero_ps(), t));
    memcpy(&u, &r, 4);
    return u;
}

u32 port_sh4_fipr_nan(f32 a0, f32 a1, f32 a2, f32 a3, f32 b0, f32 b1, f32 b2, f32 b3)
{
    f32 a[4] = {a0, a1, a2, a3}, b[4] = {b0, b1, b2, b3};
    return inner(a, 1u, b);
}

void port_sh4_ftrv_nan(f32 x, f32 y, f32 z, f32 w, __m128 *out)
{
    f32 v[4] = {x, y, z, w};
    u32 r[4];
    for (u32 row = 0; row < 4u; row++) r[row] = inner((const f32 *)port_sh4_xf + row, 4u, v);
    memcpy(out, r, sizeof r);
}
#pragma optimize("", on)

void sh4_frchg(void)
{
    if (port_sh4_mode & SH4_MODE_PR) return;
    for (int i = 0; i < 16; i += 4) {
        __m128i *f = (__m128i *)(port_sh4_fr + i), *x = (__m128i *)(port_sh4_xf + i);
        __m128i t = _mm_loadu_si128(f);
        _mm_storeu_si128(f, _mm_loadu_si128(x));
        _mm_storeu_si128(x, t);
    }
    port_sh4_xf_stale = 1u;
    port_sh4_mode ^= SH4_MODE_FR;
}

void sh4_fschg(void) { sh4f_fschg(); }

void sh4_fpchg(void) { port_sh4_mode ^= SH4_MODE_PR; }

u32 sh4_sz(void) { return (port_sh4_mode & SH4_MODE_SZ) != 0u; }
