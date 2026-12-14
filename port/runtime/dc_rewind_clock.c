/* The host pacer must keep moving forward. SDK timers instead resume at
 * the saved guest time. For an unchanged sequence of timer reads, reuse
 * the measured sub-frame intervals too. A different path, or exhausting
 * the bounded log, continues on the live counter from the last sample.
 * Input remains live. session_timer still records every returned value. */
#include "dc_rewind.h"
#include "session.h"

enum { SAMPLES = 16384 };
typedef struct Sample {
    u32 vb, hz;
    u64 value;
} Sample;

static Sample samples[SAMPLES];
static u64 pos, end, first, offset;

static u64 scale(u64 v, u32 from, u32 to)
{
    return (v / from) * to + (v % from) * to / from;
}

static u64 sample(u32 hz, u64 now)
{
    if (!console_rewind_ops || host_fixed_clock() || session_replaying()) return now;
    u64 value = hz ? now - scale(offset, VIRT_HZ, hz) : now;
    if (port_extra_drawing()) return value;
    Sample *p = &samples[pos % SAMPLES];
    u32 vb = port_vblank_count();
    if (pos < end && p->vb == vb && p->hz == hz) {
        value = p->value;
        if (hz) offset = scale(now - value, hz, VIRT_HZ);
        pos++;
    } else {
        p->vb = vb;
        p->hz = hz;
        p->value = value;
        end = ++pos;
        if (end - first > SAMPLES) first++;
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
    else first = end = pos = c->pos;
}
