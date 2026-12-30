/* VDP2's colour sums on whole 0x00RRGGBB words, for sat_vdp2.c. Each gives the same bits as the sum done one channel at a
 * time: a blend fits 13 bits a channel, so red and blue share a word; the rest are SSE2's saturating byte sums.
 *
 * Nearest existing: runtime/ (the PowerVR's blends) - other factors and four channels. */
#ifndef SAT_VDP2_MATH_H
#define SAT_VDP2_MATH_H

#include <emmintrin.h>
#include "sat.h"

/* a over b, a's weight (31 - ratio) / 32; ratio 0..31 */
static __inline u32 sat_v2_blend(u32 a, u32 b, int ratio)
{
    u32 wa = (u32)(31 - ratio), wb = (u32)(ratio + 1);
    u32 rb = ((a & 0xff00ffu) * wa + (b & 0xff00ffu) * wb) >> 5;
    u32 g = ((a & 0xff00u) * wa + (b & 0xff00u) * wb) >> 5;
    return (rb & 0xff00ffu) | (g & 0xff00u);
}

/* CCCTL's CCMD: a plus b, each channel held at 255 */
static __inline u32 sat_v2_add(u32 a, u32 b)
{
    __m128i sum = _mm_adds_epu8(_mm_cvtsi32_si128((int)a), _mm_cvtsi32_si128((int)b));
    return (u32)_mm_cvtsi128_si32(sum) & 0xffffffu;
}

/* a colour offset (-256..255 a channel) as what it adds and what it takes; 255 taken always leaves 0, as 256 does */
typedef struct { u32 add, sub; } SatV2Offset;

static __inline SatV2Offset sat_v2_offset_pack(const int off[3]) /* red, green, blue */
{
    SatV2Offset o = {0, 0};
    for (int i = 0; i < 3; i++) {
        int shift = 16 - 8 * i;
        if (off[i] >= 0) o.add |= (u32)off[i] << shift;
        else o.sub |= (u32)(off[i] < -255 ? 255 : -off[i]) << shift;
    }
    return o;
}

static __inline u32 sat_v2_offset(u32 c, SatV2Offset o)
{
    __m128i v = _mm_adds_epu8(_mm_cvtsi32_si128((int)c), _mm_cvtsi32_si128((int)o.add));
    return (u32)_mm_cvtsi128_si32(_mm_subs_epu8(v, _mm_cvtsi32_si128((int)o.sub))) & 0xffffffu;
}

#endif
