/* One 64 KiB hot table for both 64 MiB host banks. Aliases stamp the
 * actual host page. A write after harvest N belongs to N+1. A zero stamp
 * refers to a previous epoch, so old rewind and upload cursors stay exact. */
#ifndef XBP_DIRTY_H
#define XBP_DIRTY_H
#if defined(XBP_SOFT_WATCH) && !defined(XBP_GPU_REPLAY)
#define XBP_TRACK_RAM 1
extern u16 xbp_ww_page[32768];
extern u32 xbp_ww_now, xbp_ww_base, *xbp_ww_previous;
static __forceinline u32 xbp_page_gen(size_t page)
{
    u32 stamp = xbp_ww_page[page];
    if (stamp) return xbp_ww_base + stamp;
    return xbp_ww_previous ? xbp_ww_previous[page] : 0;
}
extern u32 xbp_light_first, xbp_light_last, xbp_light_dirty;
extern u32 xbp_tss_first, xbp_tss_last, xbp_tss_dirty;
static __forceinline void xbp_dirty_offset(u32 off, u32 bytes)
{
    u32 first = off >> 12, last = (off + bytes - 1u) >> 12;
    if (!bytes) return;
    if (first <= xbp_tss_last && last >= xbp_tss_first) xbp_tss_dirty = 1;
    if (first <= xbp_light_last && last >= xbp_light_first) xbp_light_dirty = 1;
#ifdef __clang__
    /* A scalar access spans at most two pages. PGO can otherwise turn
     * this one-iteration loop into a masked vector store at every wr32. */
    if (__builtin_constant_p(bytes) && bytes <= 4096u) {
        u16 stamp = (u16)(xbp_ww_now + 1u - xbp_ww_base);
        xbp_ww_page[first] = stamp;
        if (last != first) xbp_ww_page[last] = stamp;
        return;
    }
#endif
    do {
        xbp_ww_page[first++] = (u16)(xbp_ww_now + 1u - xbp_ww_base);
    } while (first <= last);
}
static __forceinline void xbp_dirty(const void *p, size_t bytes)
{
    size_t off = (size_t)p - (size_t)xbp_mem;
    if (off < 2u * XBP_RAM_SIZE && bytes <= 2u * XBP_RAM_SIZE - off)
        xbp_dirty_offset((u32)off, (u32)bytes);
}
#else
#define XBP_TRACK_RAM 0
#define xbp_dirty(p, n) ((void)0)
#define xbp_dirty_offset(off, n) ((void)0)
#endif
#endif
