/* Headless clock probe. A second pass has deliberately different live
 * intervals and phases, so even one missed reading fails the comparison. */
#include <assert.h>
#include "dc_rewind.h"
#include "rewind.h"
#include "rewind_preview.h"
#include "session.h"

u64 dc_game_ticks(u32 hz);
static const ConsoleRewindOps provider = {0};
const ConsoleRewindOps *console_rewind_ops = &provider;
int g_scrub_replaying;
static int enabled = 1, fixed, replay;
static u32 vb, phase, oldest, warnings, queries;
static u64 now;

int host_fixed_clock(void) { return fixed; }
int session_replaying(void) { return replay || g_scrub_replaying; }
int rewind_enabled(void) { return enabled; }
u32 port_vblank_count(void) { return vb; }
u32 host_tick_phase(int look) { assert(!look); return phase; }
u64 port_guest_ticks(u32 hz) { return now * hz / VIRT_HZ; }
void port_log(const char *fmt, ...) { (void)fmt; ++warnings; }
unsigned rewind_token_bounds(u32 *lo, u32 *hi)
{
    ++queries;
    *lo = oldest;
    *hi = vb;
    return 1;
}

enum { START = 3900, STOP = 22000, BURST = 144, READS = 2 * BURST + 1 };

static DcClock capture(void)
{
    DcClock c;
    dc_clock_capture(&c);
    return c;
}

static void frames(u32 from, u32 to, int playing)
{
    for (vb = from; vb < to; ++vb) {
        if (!playing && vb >= STOP - START) oldest = vb - (STOP - START);
        u64 base = (1ull << 33) + (u64)vb * (VIRT_HZ / 60);
        /* 144 distinct 64-bit ticks, 144 identical microsecond polls and one sound phase. */
        for (u32 i = 0; i < BURST; ++i) {
            now = playing ? now + 19 : base + i;
            assert(dc_game_ticks(VIRT_HZ) == base + i);
        }
        for (u32 i = 0; i < BURST; ++i) {
            now = playing ? now + 101 : base + BURST;
            assert(dc_game_ticks(1000000) == (base + BURST) * 1000000 / VIRT_HZ);
        }
        phase = playing ? 65536 : vb % 65536;
        assert(dc_sound_phase() == vb % 65536);
    }
}

static void window(void)
{
    frames(0, START, 0);
    DcClock start = capture();
    frames(START, STOP, 0);
    DcClock live = capture();
    assert(live.pos - start.pos == (STOP - START) * READS);
    unsigned before = queries;

    for (int i = 0; i < 3; ++i) {
        g_scrub_replaying = 1;
        dc_clock_restore(&start);
        /* An unmatched preview read must neither branch nor advance. */
        vb = START;
        phase = 999;
        assert(dc_sound_phase() == phase && capture().pos == start.pos);
        frames(START, 4200, 1);
        DcClock anchor = capture();
        frames(4200, 4251, 1);
        dc_clock_restore(&anchor);
        frames(4200, 4251, 1);
        assert(capture().pos == anchor.pos + 51 * READS);
        dc_clock_restore(&live);
        g_scrub_replaying = 0;
        DcClock back = capture();
        assert(back.pos == live.pos && back.ticks == live.ticks);
    }
    /* Resume from the predecessor of 4000. Replay must also survive
     * a second rewind before the original future has been consumed. */
    dc_clock_restore(&start);
    assert(!warnings);
    frames(START, 6000, 1);
    dc_clock_restore(&start);
    frames(START, STOP, 1);
    assert(!warnings && capture().pos == live.pos && queries == before);
}

static void branch(void)
{
    DcClock start = capture();
    for (int i = 0; i < 64; ++i) {
        now += 13;
        dc_game_ticks(VIRT_HZ);
    }
    DcClock middle = capture();
    for (int i = 0; i < 64; ++i) {
        now += 17;
        dc_game_ticks(VIRT_HZ);
    }
    dc_clock_restore(&middle);
    phase = 42;
    assert(dc_sound_phase() == 42); /* mismatch commits a branch */
    now += 37;
    assert(dc_game_ticks(VIRT_HZ) == middle.ticks + 37); /* no stale tail */
    dc_clock_restore(&start);
    for (u32 i = 1; i <= 64; ++i) {
        now += 73;
        assert(dc_game_ticks(VIRT_HZ) == start.ticks + i * 13);
    }
    phase = 0;
    assert(dc_sound_phase() == 42);
    assert(dc_game_ticks(VIRT_HZ) == middle.ticks + 37);
    assert(capture().pos == middle.pos + 2 && !warnings);
}

static void wrap(void)
{
    /* Run past the 8M directory wrap, reclaiming expired blocks. */
    DcClock start = capture();
    oldest = STOP;
    for (u32 i = 0; i < 3000000; ++i) {
        now += 3;
        assert(dc_game_ticks(VIRT_HZ) == start.ticks + 3ull * (i + 1));
    }
    dc_clock_restore(&start);
    for (u32 i = 0; i < 3000000; ++i) {
        now += 5;
        assert(dc_game_ticks(VIRT_HZ) == start.ticks + 3ull * (i + 1));
    }
    assert(!warnings && capture().pos == start.pos + 3000000);
}

int main(void)
{
    now = 123;
    enabled = 0;
    assert(dc_game_ticks(VIRT_HZ) == now);
    enabled = fixed = 1;
    assert(dc_game_ticks(VIRT_HZ) == now);
    fixed = 0;
    replay = 1;
    assert(dc_game_ticks(VIRT_HZ) == now);
    replay = 0;
    assert(!capture().pos && !queries);
    window();
    branch();
    wrap();
    enabled = 0;
    DcClock last = capture();
    dc_clock_discard();
    now += 99;
    assert(dc_game_ticks(VIRT_HZ) == last.ticks + 99 && capture().pos == last.pos);
    enabled = 1;
    branch();
    dc_clock_discard();
    return 0;
}
