/* The host pacer must keep moving forward. SDK timers instead resume at
 * the saved guest time. For an unchanged sequence of timer reads, reuse
 * the measured sub-frame intervals too. A different path, or exhausting
 * the bounded log, continues on the live counter from the last sample.
 * Keep one slot per read, even for identical polls. A checkpoint or
 * preview anchor can land between any two reads. Same-process only.
 * Input remains live. session_timer still records every returned value. */
#include <stdlib.h>
#include "dc_rewind.h"
#include "rewind.h"
#include "session.h"
#include "rewind_preview.h"

#ifndef DC_CLOCK_SAMPLES
#define DC_CLOCK_SAMPLES (1u << 23)
#endif
/* Grow in 64 KiB blocks without moving live data. The x86 ceiling is
 * 128 MiB, enough for 27,000 reads/s over 300 s plus a predecessor. */
enum { SAMPLES = DC_CLOCK_SAMPLES, BLOCK = SAMPLES < 4096 ? SAMPLES : 4096,
       BLOCKS = SAMPLES / BLOCK, RESERVE = 1u << 20 };
_Static_assert(SAMPLES % BLOCK == 0, "whole clock blocks required");
typedef struct Sample {
    u32 vb, hz;
    u64 value;
} Sample;

static Sample *blocks[BLOCKS];
static u64 pos, end, first, offset;

void dc_clock_discard(void)
{
    for (u32 i = 0; i < BLOCKS; ++i) {
        free(blocks[i]);
        blocks[i] = NULL;
    }
    first = end = pos; /* keep guest time continuous when turned off */
}

static Sample *reading(u64 at)
{
    u32 slot = (u32)(at % SAMPLES);
    return &blocks[slot / BLOCK][slot % BLOCK];
}

/* Only on entry to an unallocated block. Recycle beyond the former
 * million-read reserve once the entire oldest block predates history.
 * The base retains a predecessor which can be older than the setting. */
static Sample *new_block(void)
{
    u64 after = first + BLOCK - first % BLOCK;
    u32 lo, hi;
    int reusable = pos >= after + RESERVE &&
                   (!rewind_token_bounds(&lo, &hi) || reading(after - 1)->vb < lo);
    if (!reusable) {
        Sample *p = malloc(BLOCK * sizeof *p);
        if (p || pos < after) return p;
        /* Under memory pressure retain the newest complete suffix. */
    }
    u32 old = (u32)(first % SAMPLES) / BLOCK;
    Sample *p = blocks[old];
    blocks[old] = NULL;
    first = after;
    return p;
}

static void record(u32 vb, u32 hz, u64 value)
{
    u32 block = (u32)(pos % SAMPLES) / BLOCK;
    if (!blocks[block]) {
        blocks[block] = new_block();
        if (!blocks[block]) {
            first = end = ++pos; /* never advertise a hole as replayable */
            return;
        }
    }
    *reading(pos) = (Sample){vb, hz, value};
    end = ++pos;
    if (end - first > SAMPLES) first = end - SAMPLES;
}

static u64 scale(u64 v, u32 from, u32 to)
{
    return (v / from) * to + (v % from) * to / from;
}

static u64 sample(u32 hz, u64 now)
{
    if (!console_rewind_ops || host_fixed_clock() || (session_replaying() && !g_scrub_replaying)) return now;
    u64 value = hz && offset ? now - scale(offset, VIRT_HZ, hz) : now;
    if (!g_scrub_replaying && !rewind_enabled()) return value;
    u32 vb = port_vblank_count();
    while (g_scrub_replaying && pos < end && reading(pos)->vb < vb) pos++; /* back in step after a gap */
    const Sample *p = pos < end ? reading(pos) : NULL;
    if (p && p->vb == vb && p->hz == hz) {
        value = p->value;
        if (hz) offset = scale(now - value, hz, VIRT_HZ);
        pos++;
    } else if (!g_scrub_replaying) { /* a Scrubber preview only reads the samples */
        record(vb, hz, value);
    }
    return value;
}

u64 dc_game_ticks(u32 hz) { return sample(hz, port_guest_ticks(hz)); }

/* The sub-blank phase determines the first audible sample of a key-on. */
u32 dc_sound_phase(void) { return (u32)sample(0, host_tick_phase(0)); }

void dc_clock_capture(DcClock *c)
{
    c->pos = pos;
    c->ticks = port_guest_ticks(VIRT_HZ) - offset;
}

void dc_clock_restore(const DcClock *c)
{
    offset = port_guest_ticks(VIRT_HZ) - c->ticks;
    if (c->pos >= first && c->pos <= end) pos = c->pos;
    else if (g_scrub_replaying) pos = first; /* older than the samples kept: the live counter until they begin */
    else {
        if (c->pos < first)
            port_log("rewind: the timer readings after this moment are gone (%u kept); the replay runs on the live clock\n", (u32)(end - first));
        first = end = pos = c->pos;
    }
}
