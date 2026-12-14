/* Private read/write CE pages. The user window is already mapped.
 * Reuse released runs and zero each commit, including alignment slack. */
#ifndef DC_CE_PAGES_H
#define DC_CE_PAGES_H

static struct CePages { u32 start, size; int live; } pages[128];

static u32 ce_pages(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (!strcmp(imp->name, "ord_525")) {
        if (r[1] || r[2] != MEM_RELEASE) return unsupported(imp, args);
        for (u32 i = 0; i < _countof(pages); i++) {
            if (pages[i].live && pages[i].start == r[0]) {
                pages[i].live = 0;
                return TRUE;
            }
        }
        ce_last_error = ERROR_INVALID_ADDRESS;
        return FALSE;
    }
    if (r[0] || !r[1] || r[1] > GUEST_RAM_SIZE ||
        (r[2] & ~MEM_RESERVE) != MEM_COMMIT || r[3] != PAGE_READWRITE) return unsupported(imp, args);
    u32 size = (r[1] + 4095u) & ~4095u;
    struct CePages *best = NULL;
    for (u32 i = 0; i < _countof(pages); i++) {
        struct CePages *p = pages + i;
        if (!p->start) {
            if (!best) {
                u32 start = (local_next + 4095u) & ~4095u;
                if (start > local_end || size > local_end - start) break;
                p->start = start;
                p->size = size;
                local_next = start + size;
                best = p;
            }
            break;
        }
        if (!p->live && p->size >= size && (!best || p->size < best->size)) best = p;
    }
    if (!best) {
        ce_last_error = ERROR_NOT_ENOUGH_MEMORY;
        return 0;
    }
    best->live = 1;
    memset(ce_span(best->start, size), 0, size);
    return best->start;
}
/* malloc/new share a separate arena from the game's explicit HeapCreate.
 * Store sizes outside the guest so that a bad free cannot fabricate a
 * block header. Reuse the smallest released block large enough. */
static struct CeBlock { u32 ptr, capacity, used; } blocks[4096];
static u32 nblocks;

static u32 crt_block(u32 ptr, u32 size)
{
    struct CeBlock *old = NULL, *best = NULL;
    for (u32 i = 0; i < nblocks; i++) {
        struct CeBlock *b = blocks + i;
        if (b->used && ptr == b->ptr) old = b;
        if (!b->used && size <= b->capacity && (!best || b->capacity < best->capacity)) best = b;
    }
    if (ptr && !old) {
        port_log("Windows CE: invalid CRT block %08x\n", ptr);
        port_exit("bad CE allocation", PORT_EXIT_FAILED);
        return 0;
    }
    if (!size) {
        if (old) old->used = 0;
        return 0;
    }
    if (old && old->capacity >= size) {
        old->used = size;
        return ptr;
    }
    if (!best) {
        if (nblocks == _countof(blocks)) return 0;
        u32 p = local_resize(0, size, 0);
        if (!p) return 0;
        best = &blocks[nblocks++];
        best->ptr = p;
        best->capacity = size;
    }
    if (old) {
        memcpy(ce_span(best->ptr, old->used), ce_span(ptr, old->used), old->used);
        old->used = 0;
    }
    best->used = size;
    return best->ptr;
}
#endif
