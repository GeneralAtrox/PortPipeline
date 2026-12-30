/* Four consecutive samples of one voice. Keep the guest's sequential
 * decoder and envelope state outside these independent operations. */
#ifndef GC_DSP_SIMD_H
#define GC_DSP_SIMD_H
#include <emmintrin.h>

static __forceinline __m128i dsp_load(const s32 *p)
{
    return _mm_loadu_si128((const __m128i *)p);
}

static __forceinline void dsp_store(s32 *p, __m128i x)
{
    _mm_storeu_si128((__m128i *)p, x);
}

/* Signed 32-bit samples times unsigned 16-bit gains, with a 64-bit
 * intermediate. Subtract gain << 32 if the sample's sign bit was set.
 * Only bits shift..shift+31 of each product survive the cast to s32. */
static __forceinline __m128i dsp_product(__m128i x, __m128i gain)
{
    __m128i correction = _mm_and_si128(_mm_srai_epi32(x, 31), gain);
    return _mm_sub_epi64(_mm_mul_epu32(x, gain), _mm_slli_epi64(correction, 32));
}

static __forceinline __m128i dsp_scale(__m128i x, __m128i gain, int shift)
{
    __m128i even = dsp_product(x, gain);
    __m128i odd = dsp_product(_mm_srli_si128(x, 4), _mm_srli_si128(gain, 4));
    even = _mm_shuffle_epi32(_mm_srli_epi64(even, shift), _MM_SHUFFLE(2, 0, 2, 0));
    odd = _mm_shuffle_epi32(_mm_srli_epi64(odd, shift), _MM_SHUFFLE(2, 0, 2, 0));
    return _mm_unpacklo_epi32(even, odd);
}

/* AX multiplies in 32 bits before its arithmetic shift. */
static __forceinline __m128i dsp_ax_scale(__m128i x, __m128i gain)
{
    return _mm_srai_epi32(dsp_scale(x, gain, 0), 15);
}

static __forceinline s32 dsp_send(s32 *out, const s32 *samples, u16 *volume, u32 delta, float gain, int ax)
{
    u32 start = *volume;
    __m128i v = _mm_setr_epi32((s32)start, (s32)(start + delta), (s32)(start + 2 * delta), (s32)(start + 3 * delta));
    __m128i x = _mm_setzero_si128();
    for (u32 i = 0; i < 32; i += 4) {
        __m128i g = _mm_and_si128(v, _mm_set1_epi32(65535));
        x = ax ? dsp_ax_scale(dsp_load(samples + i), g) : dsp_scale(dsp_load(samples + i), g, 15);
        if (gain != 1) x = _mm_cvttps_epi32(_mm_mul_ps(_mm_cvtepi32_ps(x), _mm_set1_ps(gain)));
        dsp_store(out + i, _mm_add_epi32(dsp_load(out + i), x));
        v = _mm_add_epi32(v, _mm_set1_epi32((s32)(4 * delta)));
    }
    *volume = (u16)(start + 32 * delta);
    return _mm_cvtsi128_si32(_mm_srli_si128(x, 12));
}
#endif
