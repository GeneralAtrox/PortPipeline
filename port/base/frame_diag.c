/* The game thread owns the recent ring and hands each frame to the worker
 * (frame_worker.h), which packs it into the history. Staging slots carry the
 * submitting frame's metadata even when a busy GPU takes several frames. */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "present.h"
#include "frame_diag.h"
#include "frame_pack.h"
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
enum { RECENT = 16, SCRUB_FRAMES = 16384, BUDGET = 160 << 20 };
static Sample *recent; /* RECENT frames and the one being filled */
static Meta pending[FRAME_STAGES];
static FrameInfo live;
static unsigned head, used;
static int cpu, posted, held;
static u64 draws;

#include "frame_history.h"
#include "frame_worker.h"

size_t frame_history_bytes(void) { worker_drain(); return allocated; }
int frame_history_count(void) { worker_drain(); return (int)vused; }
void frame_history_hold(int on) { worker_drain(); held = on; }

const FrameInfo *frame_history(int age, const u32 **rgba)
{
    worker_drain();
    Entry *s = at(age);
    if (rgba) *rgba = s ? decode(s, age) : NULL;
    return s ? &s->meta.info : NULL;
}

static Sample *sample(int age) { return &recent[(head + RECENT - (unsigned)age) % (RECENT + 1)]; }

/* The slot being filled. It becomes the newest recent frame at complete. */
static Sample *next_sample(void)
{
    if (!recent) {
        recent = malloc((RECENT + 1) * sizeof *recent);
        if (!recent) return NULL;
        worker_drain();
        allocated += RECENT * sizeof *recent; /* the budget's charge, unchanged: it never counted the slot being filled */
    }
    return &recent[head];
}

const FrameInfo *frame_recent(const u32 **rgba) { return frame_diag_recent(0, rgba); }

/* Keep guest diagnostics independent of the display cadence and F6 holds. */
const FrameInfo *frame_diag_recent(int age, const u32 **rgba)
{
    Sample *s = age >= 0 && (unsigned)age < used ? sample(age) : NULL;
    if (rgba && s) worker_copies();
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
    worker_drain();
    Entry *s = at(age);
    scene_values_select(s ? &s->meta.fields : NULL);
}

int frame_history_save(int age, const char *bmp, const char *rec, const char *header, int *recorded)
{
    worker_drain();
    Entry *s = at(age);
    if (!s) return 0;
    *recorded = session_write_prefix(rec, header, &s->meta.cursor, s->meta.info.vb);
    return frame_write_bmp(bmp, decode(s, age), THUMB_W, THUMB_H);
}

static void clear_recent(void)
{
    worker_drain();
    worker_unmap(0); /* the display releases every texture below */
    if (recent) allocated -= RECENT * sizeof *recent;
    free(recent), recent = NULL;
    used = head = posted = 0;
    memset(pending, 0, sizeof pending);
    frame_gpu_reset();
    if (frame_display) frame_display->reset();
}

void frame_diag_reset(void)
{
    clear_recent();
    clear_history();
    live = (FrameInfo){0};
    held = 0;
}

void frame_diag_shutdown(void)
{
    const FrameDisplay *display = frame_display;
    worker_stop();
    frame_display = NULL;
    if (display) display->reset();
    frame_diag_reset();
    frame_gpu_release();
    cpu = 0;
}

void frame_diag_truncate(u32 vb)
{
    if (g_scrub_replaying) return;
    if (!vb) { frame_diag_reset(); return; }
    worker_drain();
    while (vused) {
        const FrameInfo *p = &at(0)->meta.info;
        if (p->visual_only || p->vb <= vb) break;
        discard(1);
    }
    if (!vused) clear_history();
    else restore(0, history->buffers.last);
    clear_recent();
}

static void telemetry(FrameInfo *p, u32 frame)
{
    static Json ext;
    p->frame = frame, p->vb = port_vblank_count();
    u32 hz = port_sim_hz() ? port_sim_hz() : 60u;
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
    if (!cpu && frame_display) frame_diag_flush();
    Sample *next = next_sample();
    if (!next) return;
    cpu = posted = 1;
    live.w = w, live.h = h, live.sw = sw && sw <= w ? sw : w;
    u32 xmap[THUMB_W];
    for (u32 x = 0; x < THUMB_W; x++) xmap[x] = (2*x+1)*w / (2*THUMB_W);
    for (u32 y = 0; y < THUMB_H; y++) {
        const u32 *row = rgb + (2*y+1)*h / (2*THUMB_H) * w;
        for (u32 x = 0; x < THUMB_W; x++) {
            u32 c = row[xmap[x]];
            next->rgba[y*THUMB_W+x] = 0xff000000u | ((c & 255) << 16) | (c & 65280) | ((c >> 16) & 255);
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
        m->info.log_offset = port_log_offset();
    }
}

/* The filled slot is the newest frame. view: its pixels are still in a mapped staging texture. */
static void complete(const FrameView *view)
{
    u32 hz = port_sim_hz() ? port_sim_hz() : 60u, span = rewind_seconds();
    if (span < REWIND_SECONDS) span = REWIND_SECONDS;
    FrameJob j = {&recent[head], view ? view->pixels : NULL, view ? view->pitch : 0, hz, span * 1000u, !held};
    head = (head + 1) % (RECENT + 1);
    if (used < RECENT) used++;
    if (j.keep && !rewind_available(0)) {
        worker_drain();
        clear_history();
        j.keep = 0;
    }
    if (j.keep || j.pixels) worker_post(j);
}

/* The display's finished frames, oldest first. submitted NULL: waits for them. Leaves a free staging slot. */
static unsigned take_display(int *submitted, const Meta *submission)
{
    FrameView view[2];
    unsigned n = frame_display->poll(submitted, view, worker_unmap(0));
    for (unsigned i = 0; i < n; ++i) {
        next_sample()->meta = pending[view[i].slot];
        complete(&view[i]);
    }
    if (submitted && *submitted >= 0) pending[*submitted] = *submission;
    while (!frame_display->room(0)) frame_display->room(worker_unmap(1));
    return n;
}

void frame_diag_flush(void)
{
    if (!frame_display || cpu || g_scrub_replaying || !next_sample()) return;
    while (take_display(NULL, NULL)) {}
}

void frame_diag_poll(u32 frame)
{
    if (g_scrub_replaying) return;
    telemetry(&live, frame);
    Sample *next = next_sample();
    if (!next) return;
    if (cpu) {
        if (!posted) return;
        stamp(&next->meta);
        posted = 0;
        next->meta.info.w = live.w, next->meta.info.h = live.h, next->meta.info.sw = live.sw;
    } else {
        int slot = -1, ready = frame_display ? -1 : frame_gpu_poll(&slot, next->rgba);
        live.w = g_gfx.frame_w, live.h = g_gfx.frame_h;
        live.sw = (u32)((double)live.w / port_widescreen() + 0.5);
        Meta submission;
        stamp(&submission);
        submission.info.w = live.w, submission.info.h = live.h, submission.info.sw = live.sw;
        if (frame_display) {
            take_display(&slot, &submission);
            return;
        }
        if (ready >= 0) next->meta = pending[ready];
        if (slot >= 0) pending[slot] = submission;
        if (ready < 0) return;
    }
    complete(NULL);
}

static int peek(int slot, u32 *pixels)
{
    if (frame_display) return frame_display->peek(slot, pixels);
    return slot < 3 && frame_gpu_peek(slot, pixels);
}

/* A paused capture must not submit a new frame or advance the history.
 * Prefer the newest completed staging copy, then the recent CPU ring. */
int frame_diag_latest(const char *path, u32 *frame)
{
    static u32 pixels[THUMB_PIXELS];
    const Sample *last = used ? sample(0) : NULL;
    if (last) worker_copies();
    const u32 *best = last ? last->rgba : NULL;
    u32 number = last ? last->meta.info.frame : 0;
    if (!cpu) for (int i = 0; i < FRAME_STAGES; ++i) {
        if (pending[i].info.frame > number && peek(i, pixels)) {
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
    worker_drain();
    const FrameInfo *info = age < 0 ? &live : frame_history(age, NULL);
    if (!info) return;
    for (unsigned i = 0; i < RECENT; i++) {
        if (age >= 0) {
            frame_history(age + (int)i, &pix[i]);
        } else if (i < used) {
            Sample *s = sample((int)i);
            u32 gap = info->frame - s->meta.info.frame;
            if (gap < RECENT) pix[gap] = s->rgba;
        }
    }
    if (age < 0) {
        static u32 queued[FRAME_STAGES][THUMB_PIXELS], current[THUMB_PIXELS];
        for (int i = 0; !cpu && i < FRAME_STAGES; i++) {
            u32 gap = info->frame - pending[i].info.frame;
            if (gap < RECENT && !pix[gap] && peek(i, queued[i])) pix[gap] = queued[i];
        }
        if (!pix[0] && bmp && frame_read_bmp(bmp, current)) pix[0] = current;
    }
    frame_metrics(j, info, info->frame, pix);
}
