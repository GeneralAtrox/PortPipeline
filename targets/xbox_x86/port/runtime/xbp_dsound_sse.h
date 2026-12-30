/* Derived from s_v, never serialized. Visit slots in their original order
 * (packet events and the saturating limiter must see identical inputs). */
#include <intrin.h>
#include <emmintrin.h>
static u32 s_active[(XDS_VOICES + 31u) / 32u];

static void activate(u32 i)
{
    s_active[i >> 5] |= 1u << (i & 31u);
}

static void rebuild_active(void)
{
    memset(s_active, 0, sizeof s_active);
    for (u32 i = 0; i < XDS_VOICES; i++)
        if (s_v[i].obj && s_v[i].playing) activate(i);
}

static __forceinline s32 interpolate(s32 delta, u32 fraction)
{
    s64 product = (s64)delta * fraction;
    return (s32)((product + (product < 0 ? 65535 : 0)) >> 16);
}

/* SSE2 multiplies even dwords. Keep the low 32 bits in stereo order,
 * biasing negative products to match C's division towards zero. */
static __forceinline void accumulate(s32 *pair, s32 l, s32 r, s32 gl, s32 gr)
{
    __m128i p = _mm_mul_epu32(_mm_set_epi32(0, r, 0, l), _mm_set_epi32(0, gr, 0, gl));
    p = _mm_shuffle_epi32(p, _MM_SHUFFLE(2, 0, 2, 0));
    __m128i bias = _mm_srli_epi32(_mm_srai_epi32(p, 31), 24);
    __m128i v = _mm_srai_epi32(_mm_add_epi32(p, bias), 8);
    _mm_storel_epi64((__m128i *)pair, _mm_add_epi32(_mm_loadl_epi64((const __m128i *)pair), v));
}

static __forceinline void scale_pair(s32 *pair, f32 level)
{
    __m128 v = _mm_cvtepi32_ps(_mm_loadl_epi64((const __m128i *)pair));
    _mm_storel_epi64((__m128i *)pair, _mm_cvttps_epi32(_mm_mul_ps(v, _mm_set1_ps(level))));
}
