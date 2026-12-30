/* The SH-4's FPU state the hot helpers read without a call: FPSCR's FR|SZ|PR word, the host's rounding as one word and
 * XMTRX widened to doubles. Shared by sh4_rt.c's out-of-line helpers and tx/tc_rt_inline.h's inline ones (the judged
 * runtime's results bit for bit: sh4_vec.h, and sh4_rt.c's sh4_fmac). Plain C types: the translator C has no kit headers.
 *
 * g_sh4_rm_rz mirrors this fiber's MXCSR.RC (1: toward zero, FPSCR.RM = 1; 0: nearest). Whatever sets MXCSR sets it:
 * sh4_lds_fpscr, sh4_rt_set_fpu_mode and, as each fiber keeps its own MXCSR, a coroutine's resume (coro.c).
 * port_sh4_xf_wide holds port_sh4_xf's columns as doubles while port_sh4_xf_stale is 0. Everything that writes xf sets
 * port_sh4_xf_stale; so does whatever sets MXCSR, since the widening flushes denormals by its DAZ (FPSCR.DN). */
#ifndef PORT_SH4_FPU_H
#define PORT_SH4_FPU_H

#include "sh4_vec.h"

#define SH4_MODE_FR 0x00200000u
#define SH4_MODE_SZ 0x00100000u
#define SH4_MODE_PR 0x00080000u

extern unsigned int port_sh4_fr[16], port_sh4_xf[16];
extern unsigned int port_sh4_mode;     /* FPSCR.FR | SZ | PR in their FPSCR bit positions */
extern unsigned int g_sh4_rm_rz;
extern unsigned int port_sh4_xf_stale;
extern __m128d port_sh4_xf_wide[8];    /* column j: rows 0 and 1 in [2j], rows 2 and 3 in [2j + 1] */

void port_sh4_xf_widen(void);          /* port_sh4_xf_wide from port_sh4_xf */
void port_sh4_fpu_resync(void);        /* the mirrors again from MXCSR and xf, after either changed behind them */
/* fipr and ftrv again in the judge's operand order, for a result that is a NaN: which NaN SSE gives depends on the
 * order, and the compiler swaps the operands of the packed forms. By value: the caller's vectors stay in registers. */
unsigned int port_sh4_fipr_nan(float a0, float a1, float a2, float a3, float b0, float b1, float b2, float b3);
void port_sh4_ftrv_nan(float x, float y, float z, float w, __m128 *out);
unsigned int port_sh4_fmac_rn(float fr0, float frm, float frn); /* sh4_fmac's bits, round to nearest */

/* fschg: FPSCR.SZ toggles while PR is 0 (as the hardware: sh4_rt.c, tc_fpu.c). */
static __forceinline void sh4f_fschg(void)
{
    if (!(port_sh4_mode & SH4_MODE_PR)) port_sh4_mode ^= SH4_MODE_SZ;
}

/* fmac, sh4_rt.c's sh4_fmac: toward zero the exact double product, the double sum and its conversion each truncate, which
 * is one truncation; to nearest the sum needs TwoSum, out of line. */
static __forceinline float sh4f_fmac(float fr0, float frm, float frn)
{
    __m128d z = _mm_setzero_pd(), s;
    if (!g_sh4_rm_rz) {
        union { unsigned int u; float f; } b;
        b.u = port_sh4_fmac_rn(fr0, frm, frn);
        return b.f;
    }
    s = _mm_mul_sd(_mm_cvtss_sd(z, _mm_set_ss(fr0)), _mm_cvtss_sd(z, _mm_set_ss(frm)));
    s = _mm_add_sd(s, _mm_cvtss_sd(z, _mm_set_ss(frn)));
    return _mm_cvtss_f32(_mm_cvtsd_ss(_mm_setzero_ps(), s));
}

/* fipr (sh4_vec.h): the sum in the low lane. */
static __forceinline __m128 sh4f_fipr_ss(const float *a, const float *b)
{
    __m128 r = sh4v_fipr_ss(a, b);
    if (_mm_movemask_ps(_mm_cmpunord_ss(r, r)) & 1)
        r = _mm_castsi128_ps(_mm_cvtsi32_si128((int)port_sh4_fipr_nan(a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3])));
    return r;
}

/* ftrv XMTRX: out = XMTRX * in (out may be in): sh4_vec.h's sh4v_ftrv with the columns already widened. */
static __forceinline void sh4f_ftrv(const float *in, float *out)
{
    const __m128d *m = port_sh4_xf_wide, o = _mm_setzero_pd();
    __m128d x, y, z, w, lo, hi;
    __m128 r;
    if (port_sh4_xf_stale) port_sh4_xf_widen();
    x = _mm_cvtss_sd(o, _mm_set_ss(in[0])), y = _mm_cvtss_sd(o, _mm_set_ss(in[1]));
    z = _mm_cvtss_sd(o, _mm_set_ss(in[2])), w = _mm_cvtss_sd(o, _mm_set_ss(in[3]));
    x = _mm_unpacklo_pd(x, x), y = _mm_unpacklo_pd(y, y), z = _mm_unpacklo_pd(z, z), w = _mm_unpacklo_pd(w, w);
    lo = _mm_mul_pd(m[0], x), hi = _mm_mul_pd(m[1], x);
    lo = _mm_add_pd(lo, _mm_mul_pd(m[2], y)), hi = _mm_add_pd(hi, _mm_mul_pd(m[3], y));
    lo = _mm_add_pd(lo, _mm_mul_pd(m[4], z)), hi = _mm_add_pd(hi, _mm_mul_pd(m[5], z));
    lo = _mm_add_pd(lo, _mm_mul_pd(m[6], w)), hi = _mm_add_pd(hi, _mm_mul_pd(m[7], w));
    r = _mm_movelh_ps(_mm_cvtpd_ps(lo), _mm_cvtpd_ps(hi));
    if (_mm_movemask_ps(_mm_cmpunord_ps(r, r))) {
        __m128 n;
        port_sh4_ftrv_nan(in[0], in[1], in[2], in[3], &n);
        r = n;
    }
    _mm_storeu_ps(out, r);
}

#endif
