/* Where one game tick's time went, for the Xbox kit: the parts that stall or hide inside a tick (texture and buffer
 * uploads, shader creation on the render thread, draws pushed to the CPU path while their GPU shader was made, disc reads,
 * audio mixing, the write watch, guest allocation; waits are left out of the make time by play_stats already). Each site adds its QueryPerformanceCounter
 * time to xbp_late_acc; xbp_late_tick (xbp_late.c) turns it into one row of the base's per-tick trace (perf_parts,
 * perf_tick), written only with --play-frames. Off, a site costs one test of xbp_late_on.
 * Nearest existing: port/runtime/prof.c tc_frame - the Dreamcast runtime's sections, not linked in the Xbox kit */
#ifndef XBP_LATE_H
#define XBP_LATE_H
#include <windows.h>
#include "base.h"
#include "play_stats.h"
#include "play_hitch.h"

enum {
    XL_TEX_CREATE,   /* texture creation and its first upload (xbp_d3d_tex.c upload, no cached entry) */
    XL_TEX_UPDATE,   /* the same for a cached entry whose guest bytes changed */
    XL_BUFFER,       /* Map of the dynamic rings (xbp_d3d_gpu.c map) and GPU vertex stage buffer creation */
    XL_SHADER,       /* shader_make on the render thread: cache load, compile, device create */
    XL_GV_CPU,       /* a COUNT: draws sent to the CPU vertex path because the GPU shader was not ready */
    XL_FILE,         /* disc and hard disk reads */
    XL_AUDIO,        /* xds_pump: the DirectSound mix on the game thread */
    XL_WWATCH,       /* GetWriteWatch: ww_harvest and xbp_written */
    XL_ALLOC,        /* NtAllocateVirtualMemory */
    XL_N
};

extern int xbp_late_on;
extern u64 xbp_late_acc[XL_N];
void xbp_late_tick(void); /* once per tick, from xbp_tick_end */

static inline u64 xl_begin(void)
{
    LARGE_INTEGER t;
    if (!xbp_late_on) return 0;
    QueryPerformanceCounter(&t);
    return (u64)t.QuadPart;
}

static inline void xl_end(int part, u64 began)
{
    LARGE_INTEGER t;
    if (!began) return;
    QueryPerformanceCounter(&t);
    u64 ticks = (u64)t.QuadPart - began;
    if (xbp_late_on) xbp_late_acc[part] += ticks;
    if (part == XL_FILE) hitch_add(HT_FILE, ticks);
    else if (part == XL_AUDIO) hitch_add(HT_AUDIO, ticks);
    else if (part == XL_SHADER) hitch_add(HT_SHADER, ticks);
    else if (part <= XL_TEX_UPDATE) hitch_add(HT_TEX_UPLOAD, ticks);
    else if (part == XL_BUFFER) hitch_add(HT_GPU, ticks);
}

/* Time I/O and mixes even without a trace file. Leave the hot per-draw
 * sites gated by --play-frames. */
static inline u64 xl_io_begin(void) { return xbp_late_on ? xl_begin() : hitch_begin(); }

/* A read the title waited on (disc, or its hard disk cache): its time, and the base's loading-screen mark (256 KB within
 * half a second is a load, not a stream), in every run. */
static inline void xl_read(u64 began, u32 got)
{
    xl_end(XL_FILE, began);
    play_stats_disc(got);
}

static inline void xl_count(int part)
{
    if (xbp_late_on) xbp_late_acc[part]++;
}
#endif
