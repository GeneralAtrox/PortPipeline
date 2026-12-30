/* Included once by frame_diag.c: the compressed F6 history. Its one owner at a time is frame_worker.h's rule: the
 * worker while a frame is in flight, otherwise whoever called worker_drain. Nothing here takes a lock. */
typedef struct Entry { Meta meta; FrameCode code; } Entry; /* payload follows */
typedef struct History {
    Entry *slots[SCRUB_FRAMES];
    struct { Entry *key; u64 use; u32 pixels[THUMB_PIXELS]; } cache[RECENT];
    u64 access;
    FrameBuffers buffers;
} History;
static History *history;
static size_t allocated;
static unsigned vhead, vused;

static Entry *at(int age)
{
    if ((unsigned)age >= vused) return NULL;
    return history->slots[(vhead + SCRUB_FRAMES - 1 - (unsigned)age) % SCRUB_FRAMES];
}

static void expand(const Entry *s, u32 *pixels)
{
    const u8 *data = (const u8 *)(s+1);
    if (s->code.depth) frame_apply(data, s->code.size, s->code.shift, pixels, history->buffers.temp);
    else frame_unpack(data, s->code.size, pixels);
}

/* When the key has aged out, first is the decoded oldest retained delta.
 * Advancing this anchor never allocates or invalidates a cached lookup. */
static void restore(int age, u32 *pixels)
{
    int key = age + (int)at(age)->code.depth;
    if (key >= (int)vused) {
        key = (int)vused - 1;
        memcpy(pixels, history->buffers.first, RAW_BYTES);
    } else expand(at(key), pixels);
    while (key > age) expand(at(--key), pixels);
}

static void discard(int newest)
{
    Entry *s = at(newest ? 0 : (int)vused - 1);
    for (int i = 0; i < RECENT; ++i)
        if (history->cache[i].key == s) history->cache[i].key = NULL;
    if (!newest && vused > 1 && at((int)vused-2)->code.depth) {
        if (!s->code.depth) expand(s, history->buffers.first);
        expand(at((int)vused-2), history->buffers.first);
    }
    allocated -= sizeof *s + s->code.size;
    free(s);
    if (newest) vhead = (vhead + SCRUB_FRAMES - 1) % SCRUB_FRAMES;
    --vused;
}

static void clear_history(void)
{
    while (vused) discard(1);
    if (history) allocated -= sizeof *history;
    free(history), history = NULL;
}

static const u32 *decode(Entry *s, int age)
{
    int slot = 0;
    for (int i = 0; i < RECENT; ++i) {
        if (history->cache[i].key == s) { slot = i; break; }
        if (!history->cache[i].key || history->cache[i].use < history->cache[slot].use) slot = i;
    }
    history->cache[slot].use = ++history->access;
    if (history->cache[slot].key != s) {
        restore(age, history->cache[slot].pixels);
        history->cache[slot].key = s;
    }
    return history->cache[slot].pixels;
}

/* The rate and the span are the game's at the moment it handed the frame over. */
static void store(const Meta *m, const u32 *pixels, u32 hz, u32 span_ms)
{
    u64 time_ms = m->info.time_ms;
    if (!history) {
        history = calloc(1, sizeof *history);
        if (!history) return;
        allocated += sizeof *history;
    }
    if (vused) {
        const Meta *prev = &at(0)->meta;
        u64 delta;
        if (m->info.vb < prev->info.vb || m->info.visual_only != prev->info.visual_only) {
            for (int i = 0; i < (int)vused && !at(i)->meta.info.visual_only; ++i)
                at(i)->meta.info.visual_only = 1;
            delta = 1000 / hz;
        } else if (m->clock_source == prev->clock_source && m->clock_ms >= prev->clock_ms)
            delta = m->clock_ms - prev->clock_ms;
        else delta = (u64)(m->info.vb - prev->info.vb) * 1000 / hz;
        time_ms = prev->info.time_ms + delta;
    }
    FrameBuffers *b = &history->buffers;
    FrameCode code = frame_encode(b, pixels, vused ? at(0)->code.depth + 1 : 0);
    size_t bytes = sizeof(Entry) + code.size;
    while (vused && (vused == SCRUB_FRAMES || allocated + bytes > BUDGET ||
           time_ms - at((int)vused-1)->meta.info.time_ms > span_ms)) discard(0);
    Entry *s = malloc(bytes);
    if (!s) return;
    s->meta = *m;
    s->meta.info.time_ms = time_ms;
    s->code = code;
    memcpy(s+1, code.depth ? b->delta : b->key, code.size);
    if (!vused && code.depth) memcpy(b->first, pixels, RAW_BYTES);
    memcpy(b->last, pixels, RAW_BYTES);
    allocated += bytes;
    history->slots[vhead] = s;
    vhead = (vhead + 1) % SCRUB_FRAMES;
    ++vused;
}
