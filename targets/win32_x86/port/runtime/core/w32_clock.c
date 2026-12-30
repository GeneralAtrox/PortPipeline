#include "w32_history.h"
#include "w32_fast.h"
#include "w32_threads.h"
#include "base.h"
#include "play_stats.h"
#include <xmmintrin.h>

u32 w_ms,w_budget=120000;
u32 w_backs;
static u32 polls,latch,remaining,parked;

/* Journal only observations that moved time. Each entry counts the preceding
 * empty observations, so replay needs neither QPC nor a sleep per guest ms.
 * The cursor advances before callbacks can switch fibers or park a frame. */
typedef struct { u32 skipped,delta; } Step;
static Step *steps;
static size_t count,capacity,position;
static u32 skipped;
static u64 epoch,frame_start,idle,observations,limit,stamp;

u64 w_clock_position(void) { return observations; }

void w_clock_resume(void)
{
    if (host_fixed_clock()) return;
    frame_start=host_ticks(1000000);
    epoch=frame_start-(u64)w_ms*1000;
    idle=0;
}

/* A read-only historical GPU pick consumes the tape on temporary fibers.
 * Keep the live cursor, including polls after its last nonzero delta. */
void w_clock_park(int restore)
{
    static u64 live_observations;
    static u32 live_skipped;
    if (restore) {
        observations=live_observations;
        skipped=live_skipped;
        position=0;
        w_clock_resume();
    } else {
        live_observations=observations;
        live_skipped=skipped;
    }
}

void w_clock_cursor(Snapshot *s)
{
    size_t cursor=count;
    SAVE(cursor); SAVE(skipped); SAVE(observations);
    if (s->load) position=cursor;
}

void w_clock_reset(int commit)
{
    if (commit) count=position;
    else { limit=observations; observations=0; skipped=0; }
    position=0;
    w_clock_resume();
}

u64 w_host_begin(void)
{
    return host_fixed_clock() || w_replaying ? 0 : host_ticks(1000000);
}

void w_host_end(u64 begin)
{
    /* Modal F6, capture or pause can block inside the window pump. Never
     * charge an extended UI stop to the game's timer or burst its PCM. */
    if (begin && host_ticks(1000000)-begin>100000) {
        w_pack_pause();
        w_clock_resume();
    }
}

void w_frame_time(void)
{
    u64 now=host_ticks(1000000),span=now-frame_start;
    play_stats_tick((double)(span>idle ? span-idle : 0)/1000.0);
    frame_start=now;
    idle=0;
}

static u32 elapsed(u32 wait)
{
    ++observations;
    if (w_replaying) {
        if (observations>limit) w_fail("clock tape exhausted",w_ms);
        if (position<count && steps[position].skipped==skipped) {
            skipped=0;
            return steps[position++].delta;
        }
        ++skipped;
        return 0;
    }
    if (w_playback) {
        u32 empty,at;
        if (!session_clock_peek(W_FRAME_AT,0,0,&at) || (s32)(at-(u32)observations)<0)
            w_fail("session clock overrun",w_frames);
        if (!session_clock_peek(W_SKIP,0,0,&empty) || skipped<empty) {
            ++skipped;
            return 0;
        }
        if (session_clock(W_SKIP,0,0)!=skipped || !session_clock_replay(W_DELTA))
            w_fail("session clock mismatch",w_ms);
        skipped=0;
        u32 delta=session_clock(W_DELTA,0,1);
        if (!delta || delta>w_budget-w_ms) w_fail("session clock delta",delta);
        return delta;
    }
    u64 now=host_ticks(1000000),due=epoch+(u64)(w_ms+wait)*1000;
    if (wait && due>now) {
        pace_sleep_us(due-now);
        u64 end=host_ticks(1000000);
        idle+=end-now;
        now=end;
    }
    /* A device-open pause can reset epoch inside a multi-ms advance.
     * Its remaining ticks may then put the guest ahead of QPC. Such a
     * poll advances nothing and must not journal a wrapped delta. */
    u64 wall_ms=(now-epoch)/1000;
    if (wall_ms<=w_ms) { ++skipped; return 0; }
    u32 delta=(u32)(wall_ms-w_ms);
    if (count==capacity) {
        capacity=capacity ? capacity*2 : 4096;
        steps=realloc(steps,capacity*sizeof *steps);
        if (!steps) w_fail("clock journal",w_ms);
    }
    session_clock(W_SKIP,skipped,0);
    session_clock(W_DELTA,delta,1);
    steps[count++]=(Step){skipped,delta};
    skipped=0;
    return delta;
}

static void advance(u32 ms)
{
    int fixed=host_fixed_clock() && !w_playback;
    u32 target=w_ms+(fixed ? ms : elapsed(ms));
    /* A second fiber may already have consumed part of this interval. */
    while (fixed ? ms!=0 : w_ms<target) {
        if (fixed) --ms;
        if (++w_ms>w_budget) w_fail("guest clock budget",w_ms);
        if (host_fixed_clock()) *host_virt_ptr()=(u64)w_ms*VIRT_HZ/1000;
        w_pack_tick(1);
        if (w_thread->tid==1) w_poll_input();
        w_yield();
    }
}

/* One poll of a blocked guest thread. All guest threads share one host
 * thread, so the host may sleep only once each of them has polled since any
 * of them last ran. Until then hand over the CPU without passing time.
 * Replay ignores the sleep, so parked needs no journal or snapshot. */
void w_wait(void)
{
    if (host_fixed_clock() && !w_playback) { advance(1); return; }
    u32 live=0,before=w_ms;
    for (u32 i=0;i<16;++i) live+=threads[i].fiber && !threads[i].done && !threads[i].suspended;
    advance(++parked>live);
    if (w_ms==before) w_yield();
    else parked=0;
}

void w_advance(u32 ms)
{
    if (ms) {
        if (host_fixed_clock() && !w_playback) { advance(ms); return; }
        for (u32 begin=w_ms;w_ms-begin<ms;) w_wait();
        return;
    }
    parked=0;
    if (++polls%32==0) advance(host_fixed_clock() ? 1 : 0);
}

/* Slow calls ask for this. Several between two observations would add up to
 * more than the sound reserve. Recordings from before it keep their count. */
static int eager;
void w_clock_eager(void)
{
    eager=w_playback ? session_marked("w32due1") : !host_fixed_clock();
    if (eager) session_mark("w32due1");
}

void w_clock_due(void) { if (eager) polls|=31; }

void w_tick(XbCpu *c,u32 esp)
{
    /* xb_x87_chop.c needs the host to round to nearest and keep subnormals. */
    if ((_mm_getcsr()&0xffc0)!=0x1f80) w_fail("host rounding mode",_mm_getcsr());
    u32 saved=c->esp;
    c->esp=esp;
    parked=0;
    advance(host_fixed_clock() ? 1 : 0);
    c->esp=saved;
}

void xb_tick(XbCpu *c,u32 esp)
{
    if (++w_backs%2048==0) w_tick(c,esp);
}

u64 xb_rdtsc(void)
{
    /* 2 GHz virtual TSC. Hardware detectors calibrate against QPC or the
     * PIT. Scaling the counter leaves the tick and audio schedules alone. */
    u64 base=(u64)w_ms*2000000u;
    if (host_fixed_clock() && !w_playback) return base+w_backs%2048*960u+polls%32*640u;
    /* Instruction counters can wrap many times within one real millisecond. */
    if (stamp<base) stamp=base;
    else if (stamp<base+1999999) ++stamp;
    return stamp;
}

void xb_cpuid(u32 leaf,u32 sub,u32 out[4])
{
    (void)sub;
    memset(out,0,16);
    /* Keep CX8 consistent in both AMD feature leaves and the Win32 PF query. */
    if (!leaf) { out[0]=1; out[1]=0x68747541; out[2]=0x444d4163; out[3]=0x69746e65; }
    if (leaf==1) { out[0]=0x681; out[3]=0x06808111; }
    if (leaf==0x80000000) out[0]=0x80000001;
    if (leaf==0x80000001) { out[0]=0x681; out[3]=0x80808111; }
}

void xb_port_out(u32 port,u32 bits,u32 value)
{
    if (port!=0x43 || bits!=8 || value) w_fail("unsupported OUT",port);
    u64 ticks=xb_rdtsc(),hz=2000000000;
    u64 pit=ticks/hz*1193182+ticks%hz*1193182/hz;
    latch=(0u-(u32)pit)&65535;
    remaining=2;
}

u32 xb_port_in(u32 port,u32 bits)
{
    if (port!=0x40 || bits!=8 || !remaining) w_fail("unsupported IN",port);
    return (latch>>(8*(2-remaining--)))&255;
}

void w_state_clock(Snapshot *s)
{
    SAVE(stamp);
    SAVE(polls);
    SAVE(w_backs);
    SAVE(latch);
    SAVE(remaining);
    SAVE(w_ms);
}
