/* Which 4 KB pages of MEM1 changed, and when. Every writer marks a byte for its page: the CPU's stores (gc_mem.c and
 * gc_inline_mem.h), device writes (gc_mem_dma), a pointer handed out by gc_ram, a restored state. A reader that keeps
 * something derived from guest memory (a decoded texture, a display list) keeps the stamp of its pages too, and works it
 * out again only when the stamp moves. Marks err on the side of "changed": a needless one costs a hash, a missing one
 * would show an old texture. GC_PAGE_CHECK=1 has the readers check what they skip and stops the run on a difference.
 *
 * Nearest existing: gc_rewind.c's write watch reports pages too, but reading it resets it, so it has one reader. */
#include <string.h>
#include <stdlib.h>
#include "gc.h"
#include "gc_wgp.h"

u8 gc_dirty_pages[GC_PAGES], gc_traced_pages[GC_PAGES];
static u8 s_pinned[GC_PAGES]; /* host code may still hold a pointer into it: changed whenever it is asked about */
static u64 s_changed[GC_PAGES], s_now = 1;

void gc_pages_trace(u32 first, u32 end)
{
    for (u32 p = first; p < end; p++) gc_traced_pages[p] = gc_efb_pages[p] || (gc_mem_watch_word != 1u && p == gc_mem_watch_word >> GC_PAGE_BITS);
}

void gc_pages_mark(u32 offset, u32 n)
{
    u32 first = offset >> GC_PAGE_BITS, last;
    if (!n || offset >= GC_MEM1_SIZE) return;
    last = n > GC_MEM1_SIZE - offset ? GC_PAGES - 1u : (offset + n - 1u) >> GC_PAGE_BITS;
    memset(gc_dirty_pages + first, 1, last - first + 1u);
}

void gc_pages_pin(u32 offset, u32 n)
{
    if (!n || offset >= GC_MEM1_SIZE || n > GC_MEM1_SIZE - offset) return;
    for (u32 p = offset >> GC_PAGE_BITS; p <= (offset + n - 1u) >> GC_PAGE_BITS; p++) s_pinned[p] = 1;
}

/* When any byte of the range last changed, never 0. Equal stamps of the same range mean equal bytes. s_now only grows, and is no
 * part of a saved state: a restore marks every page instead. */
u64 gc_pages_stamp(u32 offset, u32 n)
{
    u64 newest = 1;
    if (!n || offset >= GC_MEM1_SIZE || n > GC_MEM1_SIZE - offset) return ++s_now;
    for (u32 p = offset >> GC_PAGE_BITS, last = (offset + n - 1u) >> GC_PAGE_BITS; p <= last; p++) {
        if (gc_dirty_pages[p] | s_pinned[p]) {
            gc_dirty_pages[p] = 0;
            s_changed[p] = ++s_now;
        }
        if (s_changed[p] > newest) newest = s_changed[p];
    }
    return newest;
}

int gc_pages_check(void)
{
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("GC_PAGE_CHECK");
        on = v && *v == '1';
    }
    return on;
}
