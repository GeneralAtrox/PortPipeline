/* Platform layer: the Shinobi heap (syMallocInit, syMalloc, syFree) over guest RAM (runtime/heap.c). Whatever
 * calls syMallocInit (the game's start-up, or the game's own replacement of it) chooses the region, usually from the
 * end of the boot file's BSS to the end of main RAM. Needs only those SDK names in the game's registry.
 * Shinobi's syMalloc_ object also defines the C library's malloc and free on the same allocator: a registry naming
 * them gets sy_guest_malloc / sy_guest_free (gen_port.py GUEST_CRT maps the names in game.h). */
#include "game.h"
#include "platform.h"

static Heap g_sy_heap;

void syMallocInit(void *heap, u32 size) { heap_init(&g_sy_heap, "heap", heap, size); }

void syMallocFinish(void) { heap_finish(&g_sy_heap); }

/* syMalloc's free ring stores header-inclusive units. Both results exclude
 * the header in each free block, including the one in the largest block. */
void syMallocStat(u32 *total, u32 *largest)
{
    const u32 *sentinel = g_sy_heap.ring;
    u32 sum = 0, peak = 0;
    if (g_sy_heap.first) {
        for (const u32 *p = (const u32 *)(uintptr_t)*sentinel; p != sentinel; p = (const u32 *)(uintptr_t)*p) {
            u32 available = p[1] ? (p[1] - 1) * HEAP_ALIGN : 0;
            sum += available;
            if (available > peak) peak = available;
        }
    }
    if (total) *total = sum;
    if (largest) *largest = peak;
}

void *syMalloc(u32 size) { return heap_alloc(&g_sy_heap, size); }

void syFree(void *ptr) { (void)heap_free(&g_sy_heap, ptr); }

void *sy_guest_malloc(u32 size) { return heap_alloc(&g_sy_heap, size); }

void sy_guest_free(void *ptr) { (void)heap_free(&g_sy_heap, ptr); }
