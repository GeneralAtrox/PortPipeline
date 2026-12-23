/* The game thread owns both rings. Staging slots carry the submitting
 * frame's metadata even when a busy GPU takes several frames to complete. */
#include <stdlib.h>
#include <string.h>
#include "present.h"
#include "frame_diag.h"
#include "scene_json.h"
#include "session.h"
#include "rewind.h"
#include "rewind_limits.h"
#include "rewind_preview.h"

void (*console_telemetry)(ConsoleTelemetry *, Json *);
typedef struct Meta {
    FrameInfo info;
    u64 clock_ms;
    u64 (*clock_source)(void);
    SessionCursor cursor;
    SceneValues fields;
} Meta;
typedef struct Sample {
    Meta meta;
    u32 rgba[THUMB_PIXELS];
} Sample;
/* Include both endpoints. Keep RGBA so dumps and pixel metrics are lossless. */
enum { RECENT = 16, SCRUB_HZ = 10, SCRUB_FRAMES = SCRUB_HZ * REWIND_SECONDS + 1 };
/* Allocate thumbnails only as history fills. Both rings stay in memory.
 * Scene dumps, recordings and manual save slots are user files, never cache. */
static Sample *recent, *visual[SCRUB_FRAMES], next;
static size_t allocated;
static Meta pending[3];
static FrameInfo live;
static unsigned head, used, vhead, vused;
static int cpu, posted, held;
static u64 draws;

static Sample *at(int age)
{
    if (age < 0 || (unsigned)age >= vused) return NULL;
    return visual[(vhead + SCRUB_FRAMES - 1 - (unsigned)age) % SCRUB_FRAMES];
}

size_t frame_history_bytes(void) { return allocated; }
int frame_history_count(void) { return (int)vused; }
void frame_history_hold(int on) { held = on; }

const FrameInfo *frame_history(int age, const u32 **rgba)
{
    Sample *s = at(age);
    if (rgba) *rgba = s ? s->rgba : NULL;
    return s ? &s->meta.info : NULL;
}

const FrameInfo *frame_recent(const u32 **rgba) { return frame_diag_recent(0, rgba); }

/* The last RECENT frames are kept one by one, between the timeline's 10 Hz samples. */
const FrameInfo *frame_diag_recent(int age, const u32 **rgba)
{
    Sample *s = recent && age >= 0 && (unsigned)age < used ? &recent[(head + 2 * RECENT - 1 - (unsigned)age) % RECENT] : NULL;
    if (rgba) *rgba = s ? s->rgba : NULL;
    return s ? &s->meta.info : NULL;
}

/* The recent frame presented at vb, or with dir -1 or 1 the nearest one before or after it. */
const FrameInfo *frame_diag_recent_at(u32 vb, int dir, const u32 **rgba)
{
    int found = -1;
    for (int i = 0; i < (int)used; i++) {
        u32 at_vb = frame_diag_recent(i, NULL)->vb;
        if (dir ? dir < 0 ? at_vb < vb : at_vb > vb : at_vb == vb) {
            found = i;
            if (dir <= 0) break; /* newest first: the first one before vb is the nearest */
        }
    }
    return frame_diag_recent(found, rgba);
}

void frame_history_fields(int age)
{
    Sample *s = at(age);
    scene_values_select(s ? &s->meta.fields : NULL);
}

int frame_history_save(int age, const char *bmp, const char *rec, const char *header, int *recorded)
{
    Sample *s = at(age);
    if (!s) return 0;
    *recorded = session_write_prefix(rec, header, &s->meta.cursor, s->meta.info.vb);
    return frame_write_bmp(bmp, s->rgba, THUMB_W, THUMB_H);
}

void frame_diag_reset(void)
{
    used = vused = head = vhead = 0;
    live = (FrameInfo){0};
    posted = held = 0;
    frame_gpu_reset();
}

void frame_diag_shutdown(void)
{
    frame_diag_reset();
    frame_gpu_release();
    if (recent) allocated -= RECENT * sizeof *recent;
    free(recent);
    recent = NULL;
    for (int i = 0; i < SCRUB_FRAMES; ++i) {
        if (visual[i]) allocated -= sizeof *visual[i];
        free(visual[i]);
        visual[i] = NULL;
    }
    cpu = posted = 0;
}

void frame_diag_truncate(u32 vb)
{
    if (g_scrub_replaying) return; /* a preview's restores leave the timeline alone */
    while (vused && (!vb || (!at(0)->meta.info.visual_only && at(0)->meta.info.vb > vb))) {
        vhead = (vhead + SCRUB_FRAMES - 1) % SCRUB_FRAMES;
        vused--;
    }
    used = head = 0;
    if (!vb) live = (FrameInfo){0};
    frame_gpu_reset();
}

static void telemetry(FrameInfo *p, u32 frame)
{
    static Json ext;
    p->frame = frame, p->vb = port_vblank_count();
    u32 hz = port_console.tick_hz ? port_console.tick_hz : 60u;
    p->time_ms = console_rewind_ops && console_rewind_ops->clock_ms ?
                 console_rewind_ops->clock_ms() : (u64)p->vb * 1000 / hz;
    play_stats_snapshot(&p->play);
    gfx_lock_snapshot(&p->lock);
    p->lock.dropped = g_gfx.dropped;
    audio_out_snapshot(&p->sound);
    u64 total = g_present_draws;
    p->kit = (ConsoleTelemetry){total - draws, total, 0, 0, 0};
    draws = total;
    p->extra[0] = 0;
    if (console_telemetry) {
        ext.n = 0;
        console_telemetry(&p->kit, &ext);
        if (ext.n && ext.n < sizeof p->extra) memcpy(p->extra, ext.p, ext.n+1);
    }
    if (p->kit.downmix_peak > p->sound.peak) p->sound.peak = p->kit.downmix_peak;
    p->sound.clipped += p->kit.clipped_samples;
}

void frame_diag_gpu(void)
{
    if (cpu) frame_gpu_reset();
    cpu = posted = 0;
}

void frame_diag_cpu(const u32 *rgb, u32 w, u32 h, u32 sw)
{
    if (!rgb || !w || !h) return;
    cpu = posted = 1;
    live.w = w, live.h = h, live.sw = sw && sw <= w ? sw : w;
    u32 xmap[THUMB_W];
    for (u32 x = 0; x < THUMB_W; x++) xmap[x] = (2*x+1)*w / (2*THUMB_W);
    for (u32 y = 0; y < THUMB_H; y++) {
        const u32 *row = rgb + (2*y+1)*h / (2*THUMB_H) * w;
        for (u32 x = 0; x < THUMB_W; x++) {
            u32 c = row[xmap[x]];
            next.rgba[y*THUMB_W+x] = 0xff000000u | ((c & 255) << 16) | (c & 65280) | ((c >> 16) & 255);
        }
    }
}

static void stamp(Meta *m)
{
    m->info = live;
    /* A staged readback can finish after the room has closed. */
    m->info.visual_only = rewind_online() != 0;
    m->clock_ms = live.time_ms;
    m->clock_source = console_rewind_ops ? console_rewind_ops->clock_ms : NULL;
    if (rewind_available(0)) {
        session_cursor(&m->cursor);
        m->info.reads = m->cursor.reads;
        scene_values_capture(&m->fields);
        m->info.log_offset = g_port_log ? (u64)_ftelli64(g_port_log) : 0;
    }
}

void frame_diag_poll(u32 frame)
{
    telemetry(&live, frame);
    if (cpu) {
        if (!posted) return;
        posted = 0;
        stamp(&next.meta);
    } else {
        int slot, ready = frame_gpu_poll(&slot, next.rgba);
        live.w = g_gfx.frame_w, live.h = g_gfx.frame_h;
        live.sw = (u32)((double)live.w / port_widescreen() + 0.5);
        if (ready >= 0) next.meta = pending[ready];
        if (slot >= 0) stamp(&pending[slot]);
        if (ready < 0) return;
    }
    if (!recent) {
        recent = malloc(RECENT * sizeof *recent);
        if (!recent) return;
        allocated += RECENT * sizeof *recent;
    }
    recent[head] = next;
    head = (head + 1) % RECENT;
    if (used < RECENT) used++;
    if (!rewind_available(0)) {
        vused = 0;
        return;
    }
    if (held) return;
    /* A mode switch can restart the provider clock. Bridge that boundary
     * with guest ticks, then keep measuring from the new clock's origin.
     * The raw clock travels with its sample, including after a rewind. */
    if (vused) {
        const Meta *prev = &at(0)->meta;
        u32 hz = port_console.tick_hz ? port_console.tick_hz : 60u;
        u64 delta;
        if (next.meta.info.vb < prev->info.vb || next.meta.info.visual_only != prev->info.visual_only) {
            /* Cross each room or clock boundary once. Consecutive online
             * frames still use their timestamps for the 10 Hz sampler. */
            for (int i = 0; i < (int)vused && !at(i)->meta.info.visual_only; ++i)
                at(i)->meta.info.visual_only = 1;
            delta = 1000 / SCRUB_HZ;
        } else if (next.meta.clock_source == prev->clock_source && next.meta.clock_ms >= prev->clock_ms)
            delta = next.meta.clock_ms - prev->clock_ms;
        else delta = (u64)(next.meta.info.vb - prev->info.vb) * 1000 / hz;
        next.meta.info.time_ms = prev->info.time_ms + delta;
    }
    u64 ms = next.meta.info.time_ms;
    /* Keep the 601-sample memory ceiling. Longer windows sample at 5
     * or 2 Hz. Off and short windows retain the standard minute of F6. */
    unsigned span = rewind_seconds();
    if (span < REWIND_SECONDS) span = REWIND_SECONDS;
    unsigned period = span * 1000 / (SCRUB_FRAMES - 1);
    if (vused && ms / period == at(0)->meta.info.time_ms / period) return;
    if (!visual[vhead]) {
        visual[vhead] = malloc(sizeof next);
        if (!visual[vhead]) return;
        allocated += sizeof next;
    }
    *visual[vhead] = next;
    vhead = (vhead + 1) % SCRUB_FRAMES;
    if (vused < SCRUB_FRAMES) vused++;
    while (vused && ms - at((int)vused-1)->meta.info.time_ms > span * 1000) vused--;
}

/* A paused capture must not submit a new frame or advance the history.
 * Prefer the newest completed staging copy, then the recent CPU ring. */
int frame_diag_latest(const char *path, u32 *frame)
{
    static u32 pixels[THUMB_PIXELS];
    const Sample *last = used ? &recent[(head + RECENT - 1) % RECENT] : NULL;
    const u32 *best = last ? last->rgba : NULL;
    u32 number = last ? last->meta.info.frame : 0;
    if (!cpu) for (int i = 0; i < 3; ++i) {
        if (pending[i].info.frame > number && frame_gpu_peek(i, pixels)) {
            best = pixels;
            number = pending[i].info.frame;
        }
    }
    *frame = number;
    return best && frame_write_bmp(path, best, THUMB_W, THUMB_H);
}

void frame_diag_json(Json *j, int age, const char *bmp)
{
    const u32 *pix[16] = {0};
    FrameInfo *info = age < 0 ? &live : &at(age)->meta.info;
    for (unsigned i = 0; i < RECENT; i++) {
        if (age >= 0) {
            Sample *s = at(age+(int)i);
            if (s) pix[i] = s->rgba;
        } else if (i < used) {
            Sample *s = &recent[(head+RECENT-1-i)%RECENT];
            u32 gap = info->frame - s->meta.info.frame;
            if (gap < RECENT) pix[gap] = s->rgba;
        }
    }
    if (age < 0) {
        static u32 queued[3][THUMB_PIXELS], current[THUMB_PIXELS];
        for (int i = 0; !cpu && i < 3; i++) {
            u32 gap = info->frame - pending[i].info.frame;
            if (gap < RECENT && !pix[gap] && frame_gpu_peek(i, queued[i])) pix[gap] = queued[i];
        }
        if (!pix[0] && bmp && frame_read_bmp(bmp, current)) pix[0] = current;
    }
    frame_metrics(j, info, info->frame, pix);
}
