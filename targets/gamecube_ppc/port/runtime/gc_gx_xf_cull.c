/* Whether a GPU XF draw misses the picture, from its vertices as decoded.
 *
 * Every vertex must be outside one plane of the native view and one of the display's, by two EFB pixels (the 12.4 snap,
 * the display's rounded scissor) and by a bound on the rounding error of the transform. Each test is a convex function of
 * the vertex, eye plane or not, so what holds at the corners holds across the triangle. The first visible vertex ends
 * the test, which keeps it cheap for a draw that stays.
 *
 * Nearest existing: gx_outside (gc_gx_xf.c), which needs the vertices CPU XF has already transformed and snapped. */
#include <emmintrin.h>
#include <math.h>
#include <string.h>
#include "gc_gx_xf_gpu.h"
#include "gc_gx_display.h"

#define ROUNDING 2e-6f /* above the 9 roundings of 2^-24 on any term */

/* Bits 0..5: the vertex is beyond the left, right, bottom, top, near or far plane */
static u32 beyond(f32 x, f32 y, f32 z, f32 w, f32 ex, f32 ey, f32 ez)
{
    return (u32)(x + w < -ex) | (u32)(x - w > ex) << 1 | (u32)(y + w < -ey) << 2 | (u32)(y - w > ey) << 3 |
           (u32)(z < -ez) << 4 | (u32)(z - w > ez) << 5;
}

int gx_xf_outside(const GxIn *in, u32 count, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc)
{
    const __m128 positive = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
    __m128 c[4] = {_mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps()};
    f32 k[6], scale = 1, shift = 0, mx = 4.0f / vp->Width, my = 4.0f / vp->Height;
    u32 ortho = g_gx.xf[0x1026], matrix = 64, native = 63, display = 63;
    /* A host may rasterize past the viewport, up to the scissor. */
    if ((f32)sc->left < vp->TopLeftX || (f32)sc->right > vp->TopLeftX + vp->Width ||
        (f32)sc->top < vp->TopLeftY || (f32)sc->bottom > vp->TopLeftY + vp->Height) return 0;
    memcpy(k, g_gx.xf + 0x1020, sizeof k);
    gx_display_span = 0; /* left by the last CPU draw. gx_display_prepare gives GPU draws none. */
    if (gx_display_rt) gx_xf_projection(&scale, &shift);
    if (gx_xf_f(0x101a) < 0) k[0] = -k[0], k[1] = -k[1];
    for (u32 i = 0; i < count; i++) {
        f32 v[4], a[4];
        if (in[i].pnmtx != matrix) {
            const f32 *m = (const f32 *)(g_gx.xf + 4u * (matrix = in[i].pnmtx));
            c[0] = _mm_loadu_ps(m), c[1] = _mm_loadu_ps(m + 4), c[2] = _mm_loadu_ps(m + 8), c[3] = _mm_setzero_ps();
            _MM_TRANSPOSE4_PS(c[0], c[1], c[2], c[3]);
        }
        __m128 x = _mm_mul_ps(c[0], _mm_set1_ps(in[i].pos[0])), y = _mm_mul_ps(c[1], _mm_set1_ps(in[i].pos[1]));
        __m128 z = _mm_mul_ps(c[2], _mm_set1_ps(in[i].pos[2]));
        _mm_storeu_ps(v, _mm_add_ps(_mm_add_ps(x, y), _mm_add_ps(z, c[3])));
        x = _mm_and_ps(x, positive), y = _mm_and_ps(y, positive), z = _mm_and_ps(z, positive);
        _mm_storeu_ps(a, _mm_add_ps(_mm_add_ps(x, y), _mm_add_ps(z, _mm_and_ps(c[3], positive))));
        f32 depth = ortho ? 1.0f : v[2], w = ortho ? 1.0f : -v[2], aw = ortho ? 1.0f : a[2];
        f32 px = k[0] * v[0] + k[1] * depth, py = k[2] * v[1] + k[3] * depth, pz = k[4] * v[2] + k[5] + w;
        f32 ax = fabsf(k[0]) * a[0] + fabsf(k[1]) * aw, ay = fabsf(k[2]) * a[1] + fabsf(k[3]) * aw;
        f32 az = fabsf(k[4]) * a[2] + fabsf(k[5]), sx = mx * fabsf(w), sy = my * fabsf(w);
        f32 ey = sy + ROUNDING * (ay + aw), ez = ROUNDING * (az + aw);
        native &= beyond(px, py, pz, w, sx + ROUNDING * (ax + aw), ey, ez);
        display &= beyond(px * scale + w * shift, py, pz, w,
                          sx + ROUNDING * (fabsf(scale) * ax + fabsf(shift) * aw + aw), ey, ez);
        if (!native || !display) return 0;
    }
    return 1;
}
