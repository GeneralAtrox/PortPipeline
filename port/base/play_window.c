/* The recent frame times (play_window.h): a ring of the last 2048 shown frames' make times with the time each was shown,
 * and a 0.1 ms histogram of the stretch since the last mark. Filled from play_stats.c's make time, so it reads exactly what
 * the play verdict reads; off (nothing added) when play_stats is off. Readers are approximate across threads: a readout.
 *
 * Nearest existing: play_stats.c - its histograms cover the whole run for the exit verdict and cannot give the last few
 * seconds or a stretch between two switches; it is at its size limit, so this sits beside it. */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "base.h"
#include "game_log.h"
#include "play_window.h"

#define PW_RING 2048u
#define PW_BUCKETS 1024u /* 0.1 ms each: the last holds everything from 102.3 ms */
static u32 s_us[PW_RING];
static u64 s_at[PW_RING];
static volatile LONG s_n;
static u32 s_hist[PW_BUCKETS];
static u64 s_hist_n;
static volatile LONG s_fast, s_fast_n;

void play_window_fast(int on) { InterlockedExchange(&s_fast, on != 0); }
int play_window_fast_frames(void) { return (int)s_fast_n; }

void play_window_add(u64 make_us)
{
    u32 i = (u32)s_n % PW_RING, b = (u32)(make_us / 100u);
    if (s_fast) { InterlockedIncrement(&s_fast_n); return; }
    s_us[i] = make_us > 0xffffffffu ? 0xffffffffu : (u32)make_us;
    s_at[i] = GetTickCount64();
    s_hist[b < PW_BUCKETS ? b : PW_BUCKETS - 1u]++, s_hist_n++;
    InterlockedIncrement(&s_n);
}

static int cmp_u32(const void *a, const void *b)
{
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

int play_window_recent(double secs, double *fps, double *p50, double *p99)
{
    static u32 v[PW_RING];
    u64 now = GetTickCount64(), from = now - (u64)(secs * 1000.0);
    u32 n = (u32)s_n, m = 0;
    for (u32 k = 0; k < PW_RING && k < n; k++) {
        u32 i = (n - 1u - k) % PW_RING;
        if (s_at[i] < from) break;
        v[m++] = s_us[i];
    }
    *fps = m / secs, *p50 = *p99 = 0.0;
    if (!m) return 0;
    qsort(v, m, sizeof v[0], cmp_u32);
    *p50 = v[(m - 1u) / 2u] / 1000.0, *p99 = v[(u32)((m - 1u) * 0.99)] / 1000.0;
    return 1;
}

static double bucket_pct(double p)
{
    u64 rank = (u64)(p * (double)(s_hist_n - 1u)), seen = 0;
    for (u32 b = 0; b < PW_BUCKETS; b++)
        if ((seen += s_hist[b]) > rank) return (b + 1u) / 10.0; /* the bucket's upper edge, as play_stats_percentile */
    return PW_BUCKETS / 10.0;
}

void play_window_stretch(const char *label, double bar_ms)
{
    if (s_hist_n) {
        double p50 = bucket_pct(0.5), p99 = bucket_pct(0.99);
        game_log_line("frame times %s: %llu frames, make_ms p50 %.1f p99 %.1f (bar %.2f, %s)", label,
                      (unsigned long long)s_hist_n, p50, p99, bar_ms, p99 <= bar_ms ? "within" : "OVER");
    } else game_log_line("frame times %s: no frames shown", label);
    memset(s_hist, 0, sizeof s_hist), s_hist_n = 0;
}
