/* The software watch shares one harvest cursor across D3D, rewind and
 * netplay. Non-port harnesses retain the Windows reference implementation. */
#ifndef XBP_D3D_WRITTEN_H
#define XBP_D3D_WRITTEN_H
#include "xbp_late.h"
int xbp_watch_on(void);
int xbp_gv_default(void); /* xbp_d3d_gv_gpu.h */
u32 xbp_written_gen(void);
int xbp_static_written(const u8 *p, u32 bytes, u32 since, u32 *proof);
int xbp_written(const void *p, size_t n, u32 since);
void xbp_written_frame(void);
int xbp_ww_since(const u8 *base, size_t bytes, u32 *since, void **list, size_t *count);
#endif
#ifdef XBP_WRITTEN_STATE
#define WW_BYTES (2u * (size_t)XBP_RAM_SIZE)
#define WW_PAGES ((u32)(WW_BYTES >> 12))
#if XBP_TRACK_RAM
#include <stdlib.h>
#define WW_GEN(pg) xbp_page_gen(pg)
#define s_ww_now xbp_ww_now
#else
#define WW_GEN(pg) s_ww_gen[pg]
static u32 s_ww_gen[WW_PAGES], s_ww_now = 1;
static void *s_ww_list[WW_PAGES];
#endif
static int s_coalesce;

int xbp_watch_on(void)
{
    static int on = -1;
    if (on < 0) {
        int argc;
        char *const *argv = host_args(&argc);
        on = xbp_gv_default(); /* the GPU vertex path's caches need it: on with it unless asked */
        for (int i = 1; i + 1 < argc; i++)
            if (!strcmp(argv[i], "--xbox-write-watch")) on = !strcmp(argv[i + 1], "on");
#if !XBP_TRACK_RAM
        if (on) { /* a block without the watch fails the query; no reset, so boot pages stay listed for rewind */
            ULONG_PTR count = 1;
            DWORD gran;
            on = GetWriteWatch(0, xbp_mem, WW_BYTES, s_ww_list, &count, &gran) == 0;
        }
#endif
        char toggle[2] = {0};
        s_coalesce = !XBP_TRACK_RAM && on && !(GetEnvironmentVariableA("XBP_WW_COALESCE", toggle, sizeof toggle) == 1 && toggle[0] == '0');
        port_log("d3d: write watch %s, coalescing %s\n", on ? "on" : "off", s_coalesce ? "on" : "off");
    }
    return on;
}

u32 xbp_written_gen(void) { return s_ww_now; }

int xbp_written(const void *p, size_t n, u32 since)
{
    size_t at = (size_t)p - (size_t)xbp_mem;
#if XBP_TRACK_RAM
    if (!xbp_watch_on() || at >= WW_BYTES || !n || n > WW_BYTES - at) return 1;
    for (size_t pg = at >> 12; pg <= (at + n - 1u) >> 12; pg++)
        if (WW_GEN(pg) > since) return 1;
    return 0;
#else
    void *one[1];
    ULONG_PTR count = 1;
    DWORD gran;
    if (!xbp_watch_on() || (const u8 *)p < xbp_mem || at >= WW_BYTES || n > WW_BYTES - at || !n) return 1;
    for (size_t pg = at >> 12; since < s_ww_now && pg <= (at + n - 1u) >> 12; pg++) /* no stamp is newer than now */
        if (WW_GEN(pg) > since) return 1;
    size_t first = at & ~(size_t)4095u, bytes = ((at + n + 4095u) & ~(size_t)4095u) - first;
    u64 xt = xl_begin();
    int bad = GetWriteWatch(0, xbp_mem + first, bytes, one, &count, &gran) != 0;
    xl_end(XL_WWATCH, xt);
    return bad || count != 0;
#endif
}

/* A guest pointer can be written without any Lock call. For repeated small VB binds in the
 * same harvest interval, prove equality against a bounded mirror instead of another syscall.
 * Each entry owns a token. Eviction, a changed range or a new generation needs a fresh OS check.
 * Large spans stay on write watch: streaming a whole mesh through the CPU would cost more. */
#define WW_MIRROR_MAX 32768u
typedef struct WwMirror {
    const u32 *owner;
    u8 data[WW_MIRROR_MAX];
} WwMirror;
static WwMirror s_mirrors[64];

int xbp_static_written(const u8 *p, u32 bytes, u32 since, u32 *proof)
{
    if (!s_coalesce || bytes > WW_MIRROR_MAX) return xbp_written(p, bytes, since);
    WwMirror *m = &s_mirrors[(((uintptr_t)p >> 4) * 2654435761u >> 26) & 63u];
    if (m->owner == proof && *proof && since == s_ww_now) return memcmp(m->data, p, bytes) != 0;
    if (xbp_written(p, bytes, since)) return 1;
    if (m->owner != proof || !*proof) {
        memcpy(m->data, p, bytes);
        m->owner = proof;
        *proof = 1;
    }
    return 0;
}

/* The only reset while the watch is on: stamp every page written since the last one with a new generation. */
static void ww_harvest(void)
{
#if XBP_TRACK_RAM
    if (++s_ww_now - xbp_ww_base == 65535u) {
        /* Only long sessions need historical stamps. Never discard the last
         * write to a cold page while a cache or snapshot may still refer to it. */
        if (!xbp_ww_previous) {
            xbp_ww_previous = (u32 *)calloc(WW_PAGES, sizeof(u32));
            if (!xbp_ww_previous) xbp_stop("memory", "page history", WW_PAGES);
        }
        for (u32 i = 0; i < WW_PAGES; i++)
            if (xbp_ww_page[i]) xbp_ww_previous[i] = xbp_page_gen(i);
        memset(xbp_ww_page, 0, sizeof xbp_ww_page);
        xbp_ww_base = s_ww_now;
    }
#else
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
#endif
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
    size_t at = (size_t)base - (size_t)xbp_mem, n = 0;
    if ((!XBP_TRACK_RAM && !xbp_watch_on()) || at > WW_BYTES || bytes > WW_BYTES - at || ((at | bytes) & 4095u)) return -1;
    ww_harvest();
    if (list)
        for (size_t pg = at >> 12; pg < (at + bytes) >> 12; pg++)
            if (WW_GEN(pg) > *since) {
                if (n == *count) return 1;
                list[n++] = xbp_mem + (pg << 12);
            }
    *since = s_ww_now;
    if (count) *count = n;
    return 0;
}
#endif
