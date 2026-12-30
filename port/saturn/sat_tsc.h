/* Private to sat_perf.c: the time in QueryPerformanceCounter's ticks from the CPU's time stamp counter, for the readings
 * taken at every yield and poll. It feeds the frame log only: nothing the guest reads, and no choice of whose turn it is.
 * Each vertical blank reads both clocks (sat_tsc_blank) and anchors the next frame's readings to that pair, so an error
 * lasts one frame. The ratio comes from pairs 10 ms or more apart, at first, then a second. Until there is one, and
 * where the counter is not invariant, runs no faster than the clock, or stepped, a reading is the clock's own.
 * Nearest existing: port/base/perf.c, which reads the clock itself: once a sample, not at every yield. */
#ifndef SAT_TSC_H
#define SAT_TSC_H
#include <windows.h>
#include <intrin.h>

static struct {
    unsigned __int64 tsc, from_tsc; /* the last blank's pair; the pair the ratio is measured from */
    LONGLONG qpc, from_qpc;
    u32 mult;  /* the clock's ticks for one of the counter's, times 2^32; 0: not known */
    int usable; /* 0 not asked, 1 the counter is invariant, -1 it is not */
} g_tsc;

static __forceinline LONGLONG sat_tsc_now(void)
{
    LARGE_INTEGER now;
    if (g_tsc.mult) {
        unsigned __int64 d = __rdtsc() - g_tsc.tsc;
        if (!(u32)(d >> 32)) return g_tsc.qpc + (LONGLONG)(__emulu((u32)d, g_tsc.mult) >> 32);
    }
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

/* a vertical blank: the clock's own time, and the next frame's anchor. freq: the clock's ticks a second */
static LONGLONG sat_tsc_blank(LONGLONG freq)
{
    LARGE_INTEGER now;
    unsigned __int64 a, b, dt;
    LONGLONG dq;
    if (!g_tsc.usable) {
        int r[4] = {0, 0, 0, 0};
        __cpuid(r, (int)0x80000000u);
        if ((u32)r[0] >= 0x80000007u) __cpuid(r, (int)0x80000007u);
        else r[3] = 0;
        g_tsc.usable = r[3] & 0x100 ? 1 : -1;
    }
    a = __rdtsc();
    QueryPerformanceCounter(&now);
    b = __rdtsc();
    if (g_tsc.usable < 0) return now.QuadPart;
    if (b - a > 100000u) return g_tsc.mult = 0, g_tsc.from_tsc = 0, now.QuadPart; /* the thread was put aside between the two, or a step back */
    dt = a - g_tsc.from_tsc, dq = now.QuadPart - g_tsc.from_qpc;
    if (!g_tsc.from_tsc || a < g_tsc.tsc || dq < 0 || dq > 16 * freq) {
        g_tsc.mult = 0, g_tsc.from_tsc = a, g_tsc.from_qpc = now.QuadPart;
    } else if (dq >= (g_tsc.mult ? freq : freq / 100)) {
        unsigned __int64 m = (unsigned __int64)dq < 1ull << 31 && dt ? ((unsigned __int64)dq << 32) / dt : 0u;
        u32 was = g_tsc.mult, off = (u32)m > was ? (u32)m - was : was - (u32)m;
        g_tsc.mult = m >> 32 || (was && off > was / 100u) ? 0u : (u32)m; /* 1% off the last ratio: measure again */
        g_tsc.from_tsc = a, g_tsc.from_qpc = now.QuadPart;
    }
    g_tsc.tsc = a, g_tsc.qpc = now.QuadPart;
    return now.QuadPart;
}

#endif
