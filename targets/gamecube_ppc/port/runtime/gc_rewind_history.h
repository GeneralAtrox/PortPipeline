/* Retention policy for gc_rewind.c. Undo links span individual captures.
 * Only a restart point owns GPU images, devices and parked fiber stacks.
 * Thinning a restart must leave its undo link intact. */
static void evict(void)
{
    do {
        release(s_ring);
        memmove(s_ring, s_ring + 1, --s_count * sizeof *s_ring);
    } while (s_count && !s_ring->device);
    if (!s_count) return;
    /* The new oldest no longer needs a link to its predecessor. */
    u64 link = (u64)s_ring->pages * (PAGE_BYTES + sizeof *s_ring->index);
    retained -= link;
    s_ring->bytes -= link;
    free(s_ring->index);
    free(s_ring->delta);
    s_ring->index = NULL;
    s_ring->delta = NULL;
    s_ring->pages = 0;
}

static void drop_restart(Slot *p)
{
    release_state(p);
    u64 link = (u64)p->pages * (PAGE_BYTES + sizeof *p->index);
    retained -= p->bytes - link;
    p->bytes = link;
    p->graphics = 0;
}

static void thin_history(u32 tick)
{
    /* Always keep the last restart at or before the left edge. A late
     * XFB or a wide gap between large GPU snapshots can exceed 2 s. */
    u32 window = rewind_seconds() * HZ;
    while (s_count) {
        u32 next = 1;
        while (next < s_count && !s_ring[next].device) ++next;
        if (next == s_count || tick - s_ring[next].tick < window) break;
        evict();
    }
    for (u32 prev = 0, i = 1; i + 1 < s_count; ++i) {
        Slot *p = &s_ring[i], *next = p + 1;
        if (!p->device) continue;
        if (tick - next->tick < REWIND_RECENT_SECONDS * HZ) break;
        if (!next->device || next->tick - s_ring[prev].tick > 2 * HZ) {
            prev = i;
            continue;
        }
        drop_restart(p);
    }
}

/* At high MSAA a single restart can pin hundreds of MiB. Keep both
 * endpoints, merging the closest pair of intervals first. Only evict an
 * endpoint if even two complete states and the undo chain cannot fit. */
static void fit_budget(void)
{
    u64 limit = rewind_window_budget(rewind_seconds());
    while (s_count && retained > limit) {
        u32 prev = 0, middle = 0, victim = 0, shortest = ~0u;
        for (u32 i = 1; i < s_count; ++i) {
            if (!s_ring[i].device) continue;
            u32 gap = s_ring[i].tick - s_ring[prev].tick;
            if (middle && gap < shortest) shortest = gap, victim = middle;
            prev = middle;
            middle = i;
        }
        if (victim) drop_restart(&s_ring[victim]);
        else evict();
    }
}

static u64 plan(RewindUsage *u, unsigned seconds)
{
    u64 links = 0, states = 0;
    for (u32 i = 0; i < s_count; ++i) {
        const Slot *p = s_ring + i;
        links += (u64)p->pages * (PAGE_BYTES + sizeof *p->index);
        u->gpu += p->graphics;
        states += p->bytes - p->graphics;
        if (p->device) ++u->points;
    }
    u->ram = retained - u->gpu;
    /* Use measured means when available. Before the first capture allow
     * for device data, a typical dirty set and current render targets. */
    u64 delta = s_count > 1 ? links / (s_count - 1) : 1u << 20;
    u64 state = u->points ? (states - links) / u->points : 2u << 20;
    u64 gpu = u->points ? u->gpu / u->points : gc_gpu_estimate();
    u64 fixed = RAM + seconds * delta, limit = rewind_window_budget(seconds);
    u64 points = rewind_points(seconds);
    if (fixed >= limit) fixed = limit;
    if (state + gpu && points > (limit - fixed) / (state + gpu)) points = (limit - fixed) / (state + gpu);
    u->estimated_ram = fixed + points * state;
    u->estimated_gpu = points * gpu;
    return points;
}

static void usage(RewindUsage *u, unsigned seconds) { (void)plan(u, seconds); }

/* How many restart points the chosen window will hold at once */
static u32 planned_points(void)
{
    RewindUsage u = {0};
    return (u32)plan(&u, rewind_seconds());
}
