/* Compiled only for a unique SDK PSMTXConcat. GC_UNIT01 is the linked
 * address decoded from lis/addi, never a baked-in copy of its contents. */
#ifndef GC_PSMTX_H
#define GC_PSMTX_H
#include "gc_inline_mem.h"

/* Pack two guest singles in host lane order. Widening may quiet an sNaN,
 * which every arithmetic instruction does anyway. Keep the raw f1 bits
 * separately because the translated ABI also returns a[0][2] unchanged. */
static __forceinline PpcPair gc_mtx_load(u32 addr, f64 *saved)
{
    u32 offset = gc_inline_mem_offset(addr);
    u64 bits;
    if (offset <= GC_MEM1_SIZE - 8u) {
        memcpy(&bits, gc_mem1 + offset, 8);
        bits = _rotl64(_byteswap_uint64(bits), 32);
    } else {
        bits = rd32(addr);
        bits |= (u64)rd32(addr + 4u) << 32;
    }
    __m128 lanes = _mm_castsi128_ps(_mm_cvtsi64_si128((s64)bits));
    if (saved) *saved = ppc_px_lfs(_mm_cvtss_f32(lanes));
    return _mm_cvtps_pd(lanes);
}

static __forceinline u64 gc_mtx_pack(PpcPair pair)
{
    /* All results have already been rounded to single. */
    return (u64)_mm_cvtsi128_si64(_mm_castps_si128(_mm_cvtpd_ps(pair)));
}

static __forceinline void gc_mtx_write(u32 addr, const u64 words[6])
{
    u32 off = gc_inline_mem_offset(addr);
    if (off <= GC_MEM1_SIZE - 48u && (off & 4095u) <= 4096u - 48u &&
        gc_mem_watch_word == 1u && !gc_efb_pages[off >> GC_PAGE_BITS]) {
        for (int i = 0; i < 6; ++i) {
            u64 bits = _byteswap_uint64(_rotl64(words[i], 32));
            memcpy(gc_mem1 + off + i * 8, &bits, 8);
        }
        gc_dirty_pages[off >> GC_PAGE_BITS] = 1;
        return;
    }
    /* Preserve psq_st order for watches, devices and tracked pages. */
    static const u32 order[] = {0, 2, 1, 3, 4, 5};
    for (int i = 0; i < 6; ++i) {
        u32 k = order[i];
        wr32(addr + k * 8u, (u32)words[k]);
        wr32(addr + k * 8u + 4u, (u32)(words[k] >> 32));
    }
}

void gc_sdk_psmtx_concat(const TcArgs *args, GcRet *out)
{
    u32 a = args->r[0], b = args->r[1], ab = args->r[2], spe = gc_sp;
    gc_sp = spe - 64u;
    /* Keep the SDK load order and finish every read before the first
     * store, including for overlapping cached/uncached views of MEM1. */
    PpcPair x0 = gc_mtx_load(a, NULL);
    PpcPair b0 = gc_mtx_load(b, NULL);
    PpcPair b1 = gc_mtx_load(b + 8u, NULL);
    PpcPair b2 = gc_mtx_load(b + 16u, NULL);
    PpcPair x1 = gc_mtx_load(a + 16u, NULL);
    PpcPair unit = gc_mtx_load(GC_UNIT01, NULL);
    PpcPair b3 = gc_mtx_load(b + 24u, NULL);
    PpcPair y0 = gc_mtx_load(a + 8u, &out->f1);
    PpcPair y1 = gc_mtx_load(a + 24u, NULL);
    PpcPair b4 = gc_mtx_load(b + 32u, NULL);
    PpcPair b5 = gc_mtx_load(b + 40u, NULL);
    PpcPair x2 = gc_mtx_load(a + 32u, NULL);
    PpcPair y2 = gc_mtx_load(a + 40u, NULL);

    /* The paired helpers round once per instruction and select NaNs in
     * register order. Even the zero lane of Unit01 must participate. */
    PpcPair x[] = {x0, x1, x2}, y[] = {y0, y1, y2}, left[3], right[3];
    for (int i = 0; i < 3; ++i) {
        PpcPair l = ppc_ps_muls0(b0, x[i]);
        PpcPair r = ppc_ps_muls0(b1, x[i]);
        l = ppc_ps_madds1(b2, x[i], l);
        r = ppc_ps_madds1(b3, x[i], r);
        left[i] = ppc_ps_madds0(b4, y[i], l);
        r = ppc_ps_madds0(b5, y[i], r);
        right[i] = ppc_ps_madds1(unit, y[i], r);
    }
    u64 result[6];
    for (int i = 0; i < 3; ++i) {
        result[2*i] = gc_mtx_pack(left[i]);
        result[2*i + 1] = gc_mtx_pack(right[i]);
    }
    gc_mtx_write(ab, result);
    gc_rf2 = ppc_lo(left[2]);
    out->kind = 2;
    gc_sp = spe;
}
#endif
