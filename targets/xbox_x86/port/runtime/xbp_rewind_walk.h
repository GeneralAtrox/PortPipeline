/* Included once by xbp_rewind.c: the history read for the Scrubber's preview (xbp_rewind_preview.c) without changing it.
 * A checkpoint's pages are the newest mirror with each later interval's undo laid over it, newest first. Only pages that
 * differ are written, and the write watch is never reset: the next real checkpoint compares every page written here and
 * finds it as it was. Nearest existing: restore - it moves the undo chain into the mirror and drops the intervals. */
static void put_page(unsigned index, const u8 *src)
{
    static const u8 zero[PAGE_BYTES] = {0};
    size_t off = (size_t)index * PAGE_BYTES;
    u8 *dst = region[off / XBP_RAM_SIZE] + off % XBP_RAM_SIZE;
    if (!src) src = zero;
    if (memcmp(dst, src, PAGE_BYTES)) memcpy(dst, src, PAGE_BYTES);
}

void rw_image_copy(u8 *image)
{
    for (unsigned b = 0; b < 3; ++b) memcpy(image + (size_t)b * XBP_RAM_SIZE, region[b], sizes[b]);
}

void rw_image_load(const u8 *image)
{
    for (unsigned i = 0; i < PAGES; ++i) put_page(i, image + (size_t)i * PAGE_BYTES);
}

u32 rw_preview_points(u32 *oldest)
{
    u32 n = 0;
    for (unsigned i = 0; i < used; ++i) {
        Checkpoint *c = &ring[(first + i) % RW_SLOTS];
        if (c->state.data && !n++) *oldest = c->frame;
    }
    return n;
}

/* The newest checkpoint at or before a frame: guest memory is set to it, and its other state returned to load. NULL if
 * there is none, or if the game has written its cache files since: those would be read as they are now. */
RwState *rw_preview_point(u32 before)
{
    static const Page *view[PAGES];
    unsigned at = used;
    while (at) {
        unsigned slot = (first + --at) % RW_SLOTS;
        Checkpoint *c = &ring[slot];
        if (!rw_hdd_quiet(slot)) {
            port_log("rewind: no preview at %u, cache files were written after frame %u\n", before, c->frame);
            return NULL;
        }
        if (c->frame <= before && c->state.data) break;
        if (!at) return NULL;
    }
    if (!used) return NULL;
    for (unsigned i = 0; i < PAGES; ++i) view[i] = latest[i];
    for (unsigned i = used - 1; i > at; --i) {
        Checkpoint *c = &ring[(first + i) % RW_SLOTS];
        for (unsigned j = 0; j < c->count; ++j) view[c->changes[j].index] = c->changes[j].previous;
    }
    for (unsigned i = 0; i < PAGES; ++i) put_page(i, view[i] ? view[i]->data : NULL);
    return &ring[(first + at) % RW_SLOTS].state;
}
