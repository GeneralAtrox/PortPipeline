/* Included once by dc_rewind.c: checkpoints the Scrubber's preview (dc_rewind_preview.c) keeps apart from the history.
 * Nothing is evicted for them, and the history's newest checkpoint is the one the next capture is compared with again
 * once they go. Nearest existing: dc_net_remember - it evicts to make room, and belongs to a room. */

void *dc_preview_capture(int anchor)
{
    Snapshot *was = latest;
    if (!parked || !safe()) return NULL;
    keep_history = 1;
    Snapshot *s = capture_now(port_vblank_count());
    keep_history = 0;
    if (s && anchor && retained + dc_memory_bytes() > rewind_budget()) {
        release(s);
        latest = was;
        s = NULL;
    }
    return s;
}

void dc_preview_restore(void *state) { load(state); }
void dc_preview_release(void *state) { release(state); }
u32 dc_preview_vblank(const void *state) { return ((const Snapshot *)state)->vb; }

void *dc_preview_tip(void *back)
{
    static Snapshot *held;
    if (back) {
        if (held) latest = held, release(held);
        held = NULL;
        return NULL;
    }
    /* The live capture is the newest now: the one before it is the history's */
    held = rewind_token(~0u);
    if (held) held->refs++;
    return held;
}
