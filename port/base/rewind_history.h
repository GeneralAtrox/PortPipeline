/* Included once by rewind.c: what the checkpoint list keeps, drops and shows to the historical preview.
 * Callers hold the history, except where noted. */

/* Keep the left edge when provider-owned blocks or a large save put the
 * history over budget. Preserve the newest existing point if capture can
 * still fail. For a completed save the incoming point replaces it. */
static void make_room(u32 incoming)
{
    unsigned victim = 0;
    u32 best = ~0u;
    for (unsigned i = 1; i < count && (incoming || i + 1 < count); ++i) {
        u32 span = (i + 1 == count ? incoming : history[i+1].vb) - history[i-1].vb;
        if (span < best) best = span, victim = i;
    }
    evict(victim);
}

int rewind_evict_oldest(void)
{
    history_enter();
    int found = count != 0;
    if (found) make_room(0);
    history_leave();
    return found;
}

static void thin_history(u32 vb, u32 step)
{
    /* Keep the predecessor of the left edge until its successor reaches
     * that edge. Otherwise every other second starts with a dead zone. */
    u32 window = rewind_seconds() * step;
    while (count > 1 && vb - history[1].vb >= window) evict(0);
    /* Wait for the successor to reach 15 s so a fractional selection
     * inside the recent tier always has a one-second predecessor. Never
     * widen a gap caused by a missed or delayed save. */
    for (unsigned i = 1; i + 1 < count && vb - history[i+1].vb >= REWIND_RECENT_SECONDS * step; ) {
        if (history[i+1].vb - history[i-1].vb <= 2 * step) evict(i);
        else ++i;
    }
}

/* Read only, on the game's thread: the provider's token for the newest checkpoint at or before vb. It stays valid
 * while the game is parked. NULL if there is none. */
void *rewind_token(u32 vb)
{
    void *token = NULL;
    history_enter();
    for (unsigned i = provider && provider == console_rewind_ops ? count : 0; i && !token; --i)
        if (history[i-1].vb <= vb) token = history[i-1].token;
    history_leave();
    return token;
}

unsigned rewind_token_bounds(u32 *oldest, u32 *newest)
{
    history_enter();
    unsigned n = provider && provider == console_rewind_ops ? count : 0;
    if (n) *oldest = history[0].vb, *newest = history[n-1].vb;
    history_leave();
    return n;
}

int rewind_resuming(void) { return target != 0; }
