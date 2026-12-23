/* --xbox-write-watch defaults to the starting GPU vertex setting. The Windows write watch on the guest RAM block
 * allocated with MEM_WRITE_WATCH in xbp_mem.c lets the texture cache skip comparing or hashing bytes no one wrote.
 * Each present harvests and resets the whole watch once
 * (xbp_written_frame), stamping each written page with the new generation; between presents a range is asked without a
 * reset, so a write between two draws is still seen. xbp_written(p, n, since) is 0 only when no page of the range was
 * written after `since` (xbp_written_gen() when the bytes were last read); anything it cannot tell is 1. While the watch
 * is on, only this file resets it: rewind and the online digest ask xbp_ww_since for the pages written since their last
 * look, so no other reset hides a write from the texture cache, and a page rewind restores counts as written. Off, they
 * keep their own resets (xbp_ww_since returns -1). The state lives in xbp_d3d_tex.c (XBP_WRITTEN_STATE). */
#ifndef XBP_D3D_WRITTEN_H
#define XBP_D3D_WRITTEN_H
#include "xbp_late.h"
int xbp_watch_on(void);
int xbp_gv_default(void); /* xbp_d3d_gv_gpu.h */
void xbp_gv_forget(void); /* xbp_d3d_gv_ring.h */
u32 xbp_written_gen(void);
int xbp_written(const void *p, size_t n, u32 since);
void xbp_written_frame(void);
int xbp_ww_since(const u8 *base, size_t bytes, u32 *since, void **list, size_t *count);
#endif
#ifdef XBP_WRITTEN_STATE
#define WW_BYTES (2u * (size_t)XBP_RAM_SIZE)
#define WW_PAGES ((u32)(WW_BYTES >> 12))
static u32 s_ww_gen[WW_PAGES], s_ww_now = 1;
static void *s_ww_list[WW_PAGES];

int xbp_watch_on(void)
{
    static int on = -1;
    if (on < 0) {
        int argc;
        char *const *argv = host_args(&argc);
        on = xbp_gv_default(); /* the GPU vertex path's caches need it: on with it unless asked */
        for (int i = 1; i + 1 < argc; i++)
            if (!strcmp(argv[i], "--xbox-write-watch")) on = !strcmp(argv[i + 1], "on");
        if (on) { /* a block without the watch fails the query; no reset, so boot pages stay listed for rewind */
            ULONG_PTR count = 1;
            DWORD gran;
            on = GetWriteWatch(0, xbp_mem, WW_BYTES, s_ww_list, &count, &gran) == 0;
        }
        port_log("d3d: write watch %s\n", on ? "on" : "off");
    }
    return on;
}

u32 xbp_written_gen(void) { return s_ww_now; }

int xbp_written(const void *p, size_t n, u32 since)
{
    size_t at = (size_t)((const u8 *)p - xbp_mem);
    void *one[1];
    ULONG_PTR count = 1;
    DWORD gran;
    if (!xbp_watch_on() || (const u8 *)p < xbp_mem || at >= WW_BYTES || n > WW_BYTES - at || !n) return 1;
    for (size_t pg = at >> 12; since < s_ww_now && pg <= (at + n - 1u) >> 12; pg++) /* no stamp is newer than now */
        if (s_ww_gen[pg] > since) return 1;
    size_t first = at & ~(size_t)4095u, bytes = ((at + n + 4095u) & ~(size_t)4095u) - first;
    u64 xt = xl_begin();
    int bad = GetWriteWatch(0, xbp_mem + first, bytes, one, &count, &gran) != 0;
    xl_end(XL_WWATCH, xt);
    return bad || count != 0;
}

/* The only reset while the watch is on: stamp every page written since the last one with a new generation. */
static void ww_harvest(void)
{
    ULONG_PTR count = WW_PAGES;
    DWORD gran;
    s_ww_now++;
    u64 xt = xl_begin();
    int bad = GetWriteWatch(WRITE_WATCH_FLAG_RESET, xbp_mem, WW_BYTES, s_ww_list, &count, &gran) != 0;
    xl_end(XL_WWATCH, xt);
    if (bad) {
        for (u32 i = 0; i < WW_PAGES; i++) s_ww_gen[i] = s_ww_now; /* unknown: every page counts as written now */
        return;
    }
    for (ULONG_PTR i = 0; i < count; i++) s_ww_gen[(size_t)((u8 *)s_ww_list[i] - xbp_mem) >> 12] = s_ww_now;
}

void xbp_written_frame(void)
{
    if (xbp_watch_on()) ww_harvest();
}

/* Pages of [base, base + bytes) written since *since, for a caller that used to reset the watch itself. list NULL only
 * moves *since past every write so far (after a restore). -1: watch off or range outside the block (use the OS call);
 * 1: list too small; 0: done, *count pages listed. */
int xbp_ww_since(const u8 *base, size_t bytes, u32 *since, void **list, size_t *count)
{
    size_t at = (size_t)(base - xbp_mem), n = 0;
    if (!xbp_watch_on() || base < xbp_mem || at > WW_BYTES || bytes > WW_BYTES - at || ((at | bytes) & 4095u)) return -1;
    ww_harvest();
    if (list)
        for (size_t pg = at >> 12; pg < (at + bytes) >> 12; pg++)
            if (s_ww_gen[pg] > *since) {
                if (n == *count) return 1;
                list[n++] = xbp_mem + (pg << 12);
            }
    *since = s_ww_now;
    if (count) *count = n;
    return 0;
}
#endif
