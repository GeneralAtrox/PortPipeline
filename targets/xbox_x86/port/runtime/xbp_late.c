/* One row per tick of where the time went (xbp_late.h), into the base's per-tick trace; only with --play-frames. */
#include "xbp_late.h"
#include "perf.h"

int xbp_late_on;
u64 xbp_late_acc[XL_N];

void xbp_late_tick(void)
{
    static const char *const names[XL_N] = {"tex create", "tex update", "buffer", "shader create", "gv cpu draws", "file read",
                                            "audio", "write watch", "alloc"};
    static int named;
    u32 v[PERF_PARTS] = {0};
    LARGE_INTEGER f;
    if (!g_perf_frames) return;
    if (!xbp_late_on) { /* the first tick's row is empty: the sites start timing from here */
        xbp_late_on = 1;
        return;
    }
    QueryPerformanceFrequency(&f);
    for (int i = 0; i < XL_N && i < PERF_PARTS; i++)
        v[i] = (u32)(i == XL_GV_CPU ? xbp_late_acc[i] : xbp_late_acc[i] * 1000000u / (u64)f.QuadPart);
    if (!named) named = 1, perf_parts(names, XL_N < PERF_PARTS ? XL_N : PERF_PARTS);
    perf_tick(v);
    for (int i = 0; i < XL_N; i++) xbp_late_acc[i] = 0;
}
