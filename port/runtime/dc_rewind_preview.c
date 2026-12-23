/* The Dreamcast's side of the Scrubber's historical preview (base/rewind_preview.h). It runs on the checkpoint manager's
 * stack with every game fiber parked, so a restore only changes which fibers go on.
 *   - The live machine is a checkpoint outside the history: nothing is evicted to make room for it.
 *   - Renders too early to be the wanted frame are not drawn (pvr_draw.c); nothing is shown until the end.
 *   - While it replays, a checkpoint is kept every half second of the last five before the wanted frame, and one just
 *     before it, so the next step back restores one of those. Play itself pays nothing: they go when the Scrubber closes.
 * Nearest existing: dc_rewind.c - its restore commits to the checkpoint and drops the saves made after it. */
#include "dc_rewind.h"
#include "gfx/gfx.h"
#include "platform.h"
#include "rewind.h"
#include "rewind_preview.h"
#include "session.h"

enum { ANCHORS = 10, ANCHOR_STEP = PORT_VBLANK_HZ / 2, ANCHOR_SPAN = 5 * PORT_VBLANK_HZ, ANCHOR_LAST = 12 };

static struct { void *state; u32 vb; } anchors[ANCHORS];
static void *live, *history_tip;
static u32 live_vb;

static int preview_begin(void)
{
    live = dc_preview_capture(0);
    if (!live) return 0;
    live_vb = port_vblank_count();
    history_tip = dc_preview_tip(NULL);
    gfx_lock(); /* the in-between thread must not show the replay's frames: held until the live machine is back */
    port_extra_thread_hold();
    return 1;
}

static int preview_seek(u64 target)
{
    u32 latest = target > REWIND_PREVIEW_LEAD ? (u32)target - REWIND_PREVIEW_LEAD : 0;
    void *best = rewind_token(latest);
    u32 vb = best ? dc_preview_vblank(best) : 0;
    for (int i = 0; i < ANCHORS; i++)
        if (anchors[i].state && anchors[i].vb <= latest && (!best || anchors[i].vb > vb))
            best = anchors[i].state, vb = anchors[i].vb;
    if (!best) return 0;
    dc_preview_restore(best);
    return 1;
}

static void preview_end(int commit)
{
    (void)commit; /* a rewind starts from the live machine like any other (dc_rewind.c apply) */
    dc_preview_restore(live);
    for (int i = 0; i < ANCHORS; i++) dc_preview_release(anchors[i].state), anchors[i].state = NULL;
    dc_preview_release(live);
    live = NULL;
    dc_preview_tip(history_tip);
    history_tip = NULL;
    port_extra_thread_hold();
    gfx_unlock();
}

static u64 preview_bounds(u64 *oldest, u64 *newest)
{
    u32 first = 0, last = 0;
    u64 n = rewind_token_bounds(&first, &last);
    *oldest = first;
    *newest = live ? live_vb : port_vblank_count();
    return n;
}

/* The slot to fill: an empty one, or the one furthest before the wanted frame. -1: this blank has one already. */
static int anchor_slot(u32 vb)
{
    int slot = 0;
    for (int i = 0; i < ANCHORS; i++)
        if (anchors[i].state && anchors[i].vb == vb) return -1;
    for (int i = 0; i < ANCHORS; i++) {
        if (!anchors[i].state) return i;
        if (anchors[i].vb < anchors[slot].vb) slot = i;
    }
    return slot;
}

void dc_rewind_preview_park(void)
{
    u32 vb = port_vblank_count(), target = rewind_preview_target();
    if (!live || !target || vb + REWIND_PREVIEW_LEAD > target || vb + ANCHOR_SPAN < target) return;
    if ((vb % ANCHOR_STEP && vb + ANCHOR_LAST != target) || !session_preview_clean()) return;
    int slot = anchor_slot(vb);
    if (slot < 0) return;
    void *state = dc_preview_capture(1);
    if (!state) return;
    dc_preview_release(anchors[slot].state);
    anchors[slot].state = state;
    anchors[slot].vb = vb;
}

static const ConsoleScrubOps ops = {.preview_begin = preview_begin, .preview_seek = preview_seek, .preview_end = preview_end,
                                    .preview_bounds = preview_bounds};

void dc_rewind_preview_start(void) { console_scrub_ops = &ops; }
