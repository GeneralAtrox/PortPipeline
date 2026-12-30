/* Host list assembly. The bounds use every input, including any incomplete trailing primitive.
 * SSE2 has signed word min/max: flipping the sign bit orders all 65536 unsigned values. */
#include <emmintrin.h>

static void index_scan(XbpIndices *ix)
{
    const u16 *data = ix->data;
    u32 n = ix->count, i = 0, lo = 65535u, hi = 0;
    if (n >= 8u) {
        const __m128i sign = _mm_set1_epi16(-32768);
        __m128i a = _mm_set1_epi16(32767), b = sign;
        for (; i + 8u <= n; i += 8u) {
            __m128i v = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(data + i)), sign);
            a = _mm_min_epi16(a, v);
            b = _mm_max_epi16(b, v);
        }
        a = _mm_min_epi16(a, _mm_srli_si128(a, 8));
        b = _mm_max_epi16(b, _mm_srli_si128(b, 8));
        a = _mm_min_epi16(a, _mm_srli_si128(a, 4));
        b = _mm_max_epi16(b, _mm_srli_si128(b, 4));
        a = _mm_min_epi16(a, _mm_srli_si128(a, 2));
        b = _mm_max_epi16(b, _mm_srli_si128(b, 2));
        lo = (u32)_mm_extract_epi16(a, 0) ^ 32768u;
        hi = (u32)_mm_extract_epi16(b, 0) ^ 32768u;
    }
    for (; i < n; i++) {
        if (data[i] < lo) lo = data[i];
        if (data[i] > hi) hi = data[i];
    }
    ix->lo = n ? lo : 0;
    ix->hi = n ? hi + 1u : 0;
}

static u32 index_count(u32 prim, u32 n)
{
    switch (prim) {
    case 1: return n;
    case 2: return n & ~1u;
    case 3: if (n > 2u) return 2u * n;
        /* fall through */
    case 4: return n ? 2u * (n - 1u) : 0;
    case 5: return n - n % 3u;
    case 6: case 7: case 10: return n > 2u ? 3u * (n - 2u) : 0;
    case 8: return 6u * (n / 4u);
    case 9: return n >= 4u ? 6u * (n / 2u - 1u) : 0;
    default: return 0;
    }
}

/* Write once into mapped, write-combined memory. Indexed draws have already been bounded or
 * remapped to dense vertex IDs. Unsigned addition folds in both the span origin and host VB base. */
static void index_emit(u32 *out, const XbpIndices *ix, u32 base)
{
    const u16 *src = ix->data;
    u32 prim = ix->prim, n = ix->count, add = base - ix->lo;
#define EMIT(j) (*out++ = (src ? src[j] : (j)) + add)
    switch (prim) {
    case 1: case 2: case 5: {
        u32 i = 0;
        n = index_count(prim, n);
        if (src) {
            __m128i bias = _mm_set1_epi32((int)add), zero = _mm_setzero_si128();
            for (; i + 8u <= n; i += 8u, out += 8) {
                __m128i v = _mm_loadu_si128((const __m128i *)(src + i));
                _mm_storeu_si128((__m128i *)out, _mm_add_epi32(_mm_unpacklo_epi16(v, zero), bias));
                _mm_storeu_si128((__m128i *)(out + 4), _mm_add_epi32(_mm_unpackhi_epi16(v, zero), bias));
            }
        }
        for (; i < n; i++) EMIT(i);
        break;
    }
    case 3: case 4:
        for (u32 i = 0; i + 1u < n; i++) { EMIT(i); EMIT(i + 1u); }
        if (prim == 3u && n > 2u) { EMIT(n - 1u); EMIT(0u); }
        break;
    case 6:
        for (u32 i = 0; i + 2u < n; i++) {
            EMIT(i + (i & 1u)); EMIT(i + 1u - (i & 1u)); EMIT(i + 2u);
        }
        break;
    case 7: case 10:
        for (u32 i = 1; i + 1u < n; i++) { EMIT(0u); EMIT(i); EMIT(i + 1u); }
        break;
    case 8: case 9:
        for (u32 i = 0; i + 3u < n; i += prim == 8u ? 4u : 2u) {
            EMIT(i); EMIT(i + 1u); EMIT(i + 2u);
            if (prim == 8u) { EMIT(i); EMIT(i + 2u); EMIT(i + 3u); }
            else { EMIT(i + 1u); EMIT(i + 3u); EMIT(i + 2u); }
        }
        break;
    }
#undef EMIT
}
