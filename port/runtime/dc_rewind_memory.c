/* File-mapped guest storage has aliases. Compare the canonical views once.
 * Immutable blocks let the base evict either end of history and let a menu
 * save outlive the ring. Never reset Windows write tracking or touch a guard. */
#include <windows.h>
#include <emmintrin.h>
#include <stdlib.h>
#include <string.h>
#include "dc_rewind.h"
#include "dc_rewind_memory.h"
#include "dc_rewind_game.h"
#include "platform.h"
#include "aica.h"
#include "pvr.h"
#include "media/media.h"

enum { BLOCK = 64 * 1024, TA_BUFFERS = 2 * PVRX_LISTS + 1,
       MAX_REGIONS = 16 + DC_P4_BLOCKS + GUEST_RF_STACKS + TA_BUFFERS + DC_GAME_REGIONS };

/* A game without regions of its own. */
#pragma comment(linker, "/alternatename:_dc_game_region=_dc_game_region_none")
u8 *dc_game_region_none(u32 i, u32 *bytes);
u8 *dc_game_region_none(u32 i, u32 *bytes)
{
    (void)i;
    *bytes = 0;
    return NULL;
}

/* Kamui double-buffers TA lists. Keep their allocation outside the SDK
 * snapshot. Restoring a scene can cross a realloc, so snapshots identify
 * these regions by slot and copy their words back to the current address. */
static struct { u32 *words, capacity; } ta[TA_BUFFERS];

u32 *dc_ta_words(u32 slot, u32 need)
{
    if (slot >= TA_BUFFERS || need > UINT32_MAX / sizeof(u32)) return NULL;
    u32 old = ta[slot].capacity;
    if (need > old) {
        u32 cap = old ? old : 4096u;
        while (cap < need && cap < (1u << 29)) cap *= 2;
        if (cap < need) cap = need;
        u32 *p = realloc(ta[slot].words, cap * sizeof *p);
        if (!p) return NULL;
        memset(p + old, 0, (cap - old) * sizeof *p);
        ta[slot].words = p;
        ta[slot].capacity = cap;
    }
    return ta[slot].words;
}
typedef struct Block {
    unsigned refs, bytes;
    u8 data[BLOCK];
} Block;

typedef struct Region {
    u8 *base;
    u32 size;
    u32 ta_id;
} Region;

struct DcMemory {
    Region regions[MAX_REGIONS];
    MediaTalkBank *talks;
    unsigned count, used;
    Block *blocks[1];
};

static int same(const u8 *a, const u8 *b, unsigned size)
{
    /* SSE2, also available on the non-AVX2 build machines. Reduce four
     * comparisons per branch, with an exact tail for the SDK sections. */
    while (size >= 64) {
        const __m128i *x = (const __m128i *)a, *y = (const __m128i *)b;
        __m128i p = _mm_cmpeq_epi8(_mm_loadu_si128(x), _mm_loadu_si128(y));
        __m128i q = _mm_cmpeq_epi8(_mm_loadu_si128(x + 1), _mm_loadu_si128(y + 1));
        __m128i r = _mm_cmpeq_epi8(_mm_loadu_si128(x + 2), _mm_loadu_si128(y + 2));
        __m128i s = _mm_cmpeq_epi8(_mm_loadu_si128(x + 3), _mm_loadu_si128(y + 3));
        if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(p, q), _mm_and_si128(r, s))) != 65535) return 0;
        a += 64, b += 64, size -= 64;
    }
    return !memcmp(a, b, size);
}

static void add(DcMemory *m, void *base, u32 size)
{
    if (!base || !size) return;
    Region *r = &m->regions[m->count++];
    r->base = base;
    r->size = size;
}

static void regions(DcMemory *m)
{
    extern const IMAGE_DOS_HEADER __ImageBase;
    u8 *base = (u8 *)&__ImageBase;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + __ImageBase.e_lfanew);
    const IMAGE_SECTION_HEADER *h = IMAGE_FIRST_SECTION(nt);
    add(m, (void *)(uintptr_t)GUEST_RAM_BASE, GUEST_RAM_SIZE);
#if PORT_EXTRA_RAM
    add(m, (void *)(uintptr_t)GUEST_EXTRA_BASE, GUEST_RAM_SIZE);
    add(m, g_move_count, sizeof g_move_count); /* the moved tables' run-time entry counts */
#endif
    add(m, pvr_vram(), PVRX_VRAM_SIZE);
    add(m, aica_ram(), AICA_RAM_SIZE);
    add(m, (void *)guest_hw_regs(), BLOCK);
    add(m, (void *)(uintptr_t)GUEST_P4_CCN, BLOCK);
    /* Restore TMU start bits and DMA registers even across a restart from boot. */
    for (u32 i = 0; i < DC_P4_BLOCKS; ++i) add(m, dc_p4_block(i), BLOCK);
    for (u32 i = 0; i < 2u; i++) add(m, dc_utlb_array(i), 0x4000u);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, h++)
        if (!memcmp(h->Name, ".dcdata", 8) || !memcmp(h->Name, ".dcbss", 7))
            add(m, base + h->VirtualAddress, h->Misc.VirtualSize);
    for (unsigned i = 0; i < GUEST_RF_STACKS; i++) add(m, dc_rf_stack(i), GUEST_RF_STACK_SIZE);
    add(m, dc_vram_shadow(), PVRX_VRAM_SIZE);
    for (u32 i = 0; i < TA_BUFFERS; i++) if (ta[i].words) {
        add(m, ta[i].words, ta[i].capacity * sizeof(u32));
        m->regions[m->count - 1].ta_id = i + 1;
    }
    for (u32 i = 0; i < DC_GAME_REGIONS; ++i) {
        u32 size = 0;
        u8 *p = dc_game_region(i, &size);
        add(m, p, size);
    }
}

/* Payload shared between the ring and any pinned menu slots, counted once.
 * Only the manager releases blocks, after every comparison has finished. */
static u32 retained;
u32 dc_memory_bytes(void) { return retained + media_talk_saved_bytes(); }

void dc_memory_release(DcMemory *m)
{
    if (!m) return;
    media_talk_release(m->talks);
    retained -= (u32)(offsetof(DcMemory, blocks) + m->used * sizeof(Block *));
    while (m->used) {
        Block *p = m->blocks[--m->used];
        if (p && !--p->refs) {
            retained -= (u32)offsetof(Block, data) + p->bytes;
            free(p);
        }
    }
    free(m);
}

static const u8 zero[BLOCK] = {0};

/* Each worker visits different block indices. A block is never shared
 * between indices, only between snapshots of the same index. Nobody can
 * retire a snapshot until the manager joins all the workers. */
typedef struct Diff {
    const DcMemory *last;
    DcMemory *out;
    volatile LONG next, bytes, failed;
} Diff;

static void CALLBACK compare(PTP_CALLBACK_INSTANCE instance, void *arg, PTP_WORK work)
{
    Diff *d = arg;
    DcMemory *m = d->out;
    unsigned start = 0, delta = 0;
    enum { BATCH = 8 };
    unsigned next = (unsigned)InterlockedExchangeAdd(&d->next, BATCH);
    (void)instance;
    (void)work;
    for (unsigned i = 0; i < m->count; ++i) {
        Region r = m->regions[i];
        unsigned stop = start + (r.size + BLOCK - 1) / BLOCK;
        while (next < stop) {
            u32 j = (next - start) * BLOCK, bytes = min(BLOCK, r.size - j);
            Block *p = d->last ? d->last->blocks[next] : NULL;
            const u8 *src = r.base + j;
            if (!same(src, p ? p->data : zero, bytes)) {
                if (p && same(src, zero, bytes)) p = NULL;
                else {
                    p = malloc(offsetof(Block, data) + bytes);
                    if (!p) { InterlockedExchange(&d->failed, 1); goto done; }
                    p->refs = 0;
                    p->bytes = bytes;
                    memcpy(p->data, src, bytes);
                    delta += (unsigned)offsetof(Block, data) + bytes;
                }
            }
            if (p) p->refs++;
            m->blocks[next++] = p;
            if (!(next % BATCH)) next = (unsigned)InterlockedExchangeAdd(&d->next, BATCH);
        }
        start = stop;
    }
done:
    InterlockedExchangeAdd(&d->bytes, (LONG)delta);
}

DcMemory *dc_memory_capture(const DcMemory *last, u32 *delta)
{
    DcMemory layout = {0};
    regions(&layout);
    for (unsigned i = 0; i < layout.count; ++i)
        layout.used += (layout.regions[i].size + BLOCK - 1) / BLOCK;
    DcMemory *m = calloc(1, offsetof(DcMemory, blocks) + layout.used * sizeof(Block *));
    if (!m) return NULL;
    *m = layout;
    if (last && memcmp(m->regions, last->regions, sizeof m->regions)) last = NULL;
    Diff d = {last, m, 0, 0, 0};
    PTP_WORK work = CreateThreadpoolWork(compare, &d, NULL);
    if (work) for (int i = 0; i < 5; ++i) SubmitThreadpoolWork(work);
    compare(NULL, &d, work);
    if (work) {
        WaitForThreadpoolWorkCallbacks(work, FALSE);
        CloseThreadpoolWork(work);
    }
    retained += (u32)d.bytes + (u32)(offsetof(DcMemory, blocks) + m->used * sizeof(Block *));
    u32 prior = media_talk_saved_bytes();
    if (d.failed || !dc_talk_save(&m->talks)) { dc_memory_release(m); return NULL; }
    *delta = (u32)d.bytes + (media_talk_saved_bytes() - prior);
    return m;
}

void dc_memory_restore(const DcMemory *m)
{
    unsigned n = 0;
    u8 *shadow = dc_vram_shadow();
    for (unsigned i = 0; i < m->count; ++i) {
        Region r = m->regions[i];
        if (r.ta_id) r.base = (u8 *)ta[r.ta_id - 1].words;
        if (r.base == shadow) shadow = NULL;
        for (u32 j = 0; j < r.size; j += BLOCK) {
            Block *p = m->blocks[n++];
            u32 bytes = min(BLOCK, r.size - j);
            const u8 *src = p ? p->data : zero;
            if (!same(r.base + j, src, bytes)) memcpy(r.base + j, src, bytes);
        }
    }
    if (shadow) memset(shadow, 0, PVRX_VRAM_SIZE);
    dc_talk_restore(m->talks);
    dc_vram_restore();
}
