/* The play summary's long ticks. Nearest existing: perf.c splits timers
 * by shown frame across threads, which cannot attribute a game-thread stall. */
#include <windows.h>
#include <string.h>
#include "play_hitch.h"
#include "play_stats.h"

__declspec(thread) u64 hitch_ticks[HT_COUNT];

u64 hitch_begin(void)
{
    LARGE_INTEGER t;
    if (g_play_stats <= 0) return 0;
    QueryPerformanceCounter(&t);
    return (u64)t.QuadPart;
}

void hitch_end(int which, u64 start)
{
    LARGE_INTEGER t;
    if (!start) return;
    QueryPerformanceCounter(&t);
    hitch_add(which, (u64)t.QuadPart - start);
}

void hitch_reset(void) { memset(hitch_ticks, 0, sizeof hitch_ticks); }

/* A slow game-thread renderer span may already include its flip and
 * context waits. Charge only the uncovered part to rendering. */
void hitch_draw(u64 ticks)
{
    u64 accounted = hitch_ticks[HT_PRESENT] + hitch_ticks[HT_GPU];
    if (ticks > accounted) hitch_add(HT_GPU, ticks - accounted);
}

/* The tick hooks already measure elapsed time. Only the slow path converts
 * the timers or formats a message. Uninstrumented time includes descheduling.
 * A driver call inside another phase can overlap it, so show all counters. */
void hitch_report(u64 us, u64 hz)
{
    static const char *const names[] = {"present", "audio", "input", "file I/O", "GPU/draw/lock", "CPU/other"};
    double ms[HT_COUNT + 1], left = (double)us / 1000.0;
    int top = 0;
    for (int i = 0; i < HT_COUNT; ++i) {
        ms[i] = (double)hitch_ticks[i] * 1000.0 / (double)hz;
        left -= ms[i];
        if (ms[i] > ms[top]) top = i;
    }
    ms[HT_COUNT] = left > 0 ? left : 0;
    if (left > ms[top]) top = HT_COUNT;
    port_log("long tick: vblank %u %.2f ms, largest %s, CPU/other %.2f, present %.2f, audio %.2f, "
             "input %.2f, file I/O %.2f, GPU/draw/lock %.2f ms\n", port_vblank_count(), (double)us / 1000.0,
             names[top], ms[HT_COUNT], ms[HT_PRESENT], ms[HT_AUDIO], ms[HT_INPUT], ms[HT_FILE], ms[HT_GPU]);
}
