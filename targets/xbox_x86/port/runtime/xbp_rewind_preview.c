/* The original Xbox's side of the Scrubber's historical preview (base/rewind_preview.h). It runs on the scheduler with
 * every guest thread parked at the end of a Swap.
 *   - The live machine is copied whole when a preview begins (about 160 MB, and its render targets) and freed when the
 *     Scrubber closes. Nothing is held in play.
 *   - A checkpoint is read out of the history without changing it (xbp_rewind_walk.h). The game then runs on the recorded
 *     observations: the live state tape, read only (xbp_state_tape.c).
 *   - Every replayed frame is drawn, because offscreen targets carry over from frame to frame. None is presented.
 * There is no half-second tier here as on the Dreamcast: one more machine would be another 160 MB.
 * Nearest existing: xbp_state.c's Machine (the quick and rollback states) - its restore drops the history. */
#include <stdlib.h>
#include <string.h>
#include "xbp_rewind_internal.h"
#include "xbp_d3d.h"
#include "present.h"
#include "rewind.h"
#include "rewind_preview.h"

static struct {
    RwState state;
    u8 *memory;
    XbpVsh *programs[VSH_MAX];
    u32 frame, w, h;
} live;

static void release(void)
{
    rw_thread_drop(RW_PREVIEW);
    rw_gpu_drop(RW_PREVIEW);
    rw_query_drop(RW_PREVIEW);
    rw_blocks_drop(RW_PREVIEW);
    rw_hdd_drop(RW_PREVIEW);
    free(live.memory);
    free(live.state.data);
    memset(&live, 0, sizeof live);
}

static int preview_begin(void)
{
    if (!rw_enabled || live.memory || xbp_state_active <= 0 || xbp_state_loading || rw_hdd_busy()) return 0;
    live.state.slot = RW_PREVIEW;
    live.memory = (u8 *)malloc(RW_IMAGE_BYTES);
    if (!live.memory) return 0;
    xbp_audio_pause();
    if (!rw_transfer(&live.state, 0) || !rw_hdd_capture(RW_PREVIEW)) {
        release();
        return 0;
    }
    rw_image_copy(live.memory);
    memcpy(live.programs, g_xbp_vsh, sizeof live.programs);
    live.frame = xbp_frame_number();
    live.w = g_gfx.frame_w;
    live.h = g_gfx.frame_h;
    return 1;
}

/* Everything beside guest memory. rw_shaders frees the programs made after the checkpoint, but the live machine still
 * needs its own: the table is swapped around it, and only programs the replay made are freed. */
static int load(RwState *s)
{
    for (u32 i = 0; i < VSH_MAX; i++) {
        if (g_xbp_vsh[i] != live.programs[i]) free(g_xbp_vsh[i]);
        g_xbp_vsh[i] = live.programs[i];
    }
    g_xbp_nvsh = 0;
    int ok = rw_transfer(s, 1) && rw_hdd_restore(s->slot);
    for (u32 i = g_xbp_nvsh; i < VSH_MAX; i++) g_xbp_vsh[i] = NULL;
    return ok;
}

static int preview_seek(u64 target)
{
    if (target <= REWIND_PREVIEW_LEAD || live.w != g_gfx.frame_w || live.h != g_gfx.frame_h) return 0;
    RwState *s = rw_preview_point((u32)target - REWIND_PREVIEW_LEAD);
    if (!s) return 0;
    xbp_state_loading = 1; /* from here the game's clock, pads and disc come from the tape, and nothing is heard or shown */
    return load(s);
}

static void preview_end(int commit)
{
    (void)commit; /* a rewind starts from the live machine like any other (xbp_rewind.c) */
    rw_image_load(live.memory);
    if (!load(&live.state)) xbp_stop("rewind", "could not return from the preview", live.frame);
    xbp_state_loading = 0;
    xbp_tape_preview_end();
    port_log("rewind: preview closed, back at %u\n", xbp_frame_number());
    release();
}

static u64 preview_bounds(u64 *oldest, u64 *newest)
{
    u32 first = 0;
    u64 n = rw_preview_points(&first);
    *oldest = first;
    *newest = live.memory ? live.frame : xbp_frame_number();
    return n;
}

const ConsoleScrubOps xbp_scrub_ops = {.preview_begin = preview_begin, .preview_seek = preview_seek, .preview_end = preview_end,
                                       .preview_bounds = preview_bounds};
