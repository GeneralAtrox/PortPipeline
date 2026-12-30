/* Guest ABI for native_c. Use the same alias mapping and big-endian words as translated code.
 * The four scalar accesses also handle unaligned vectors spanning an alias boundary. */
#pragma once
#include "tc_rt.h"
#include "xb_rate.h"
#include <xmmintrin.h>

extern __declspec(thread) u32 tc_sp, tc_r13, tc_vr[128][4];
void xb_native_c_init(void);
void xb_native_c_reset(void);

#define nc_rd32 rd32
#define nc_wr32 wr32
#define nc_rdf32 rdf32
static __forceinline void nc_wrf32(u32 a, f32 v)
{
    union { u32 w; f32 f; } bits;
    bits.f = v;
    wr32(a, bits.w);
}
static __forceinline __m128 nc_load_vec4f_be(u32 a)
{
    return _mm_castsi128_ps(_mm_setr_epi32((int)rd32(a), (int)rd32(a + 4), (int)rd32(a + 8), (int)rd32(a + 12)));
}
static __forceinline void nc_store_vec4f_be(u32 a, __m128 v)
{
    u32 w[4];
    _mm_storeu_si128((__m128i *)w, _mm_castps_si128(v));
    for (unsigned i = 0; i < 4; i++) wr32(a + 4 * i, w[i]);
}
