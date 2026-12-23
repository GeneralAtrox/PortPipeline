/* A model's display list is the same bytes tick after tick, and each run of it walked them again to find where every
 * command starts. The commands' places are kept here by the list's address, for as long as its pages are not written:
 * the CPU's stores, DMA, an EFB copy's write-back and a restored state all move the pages' stamp (gc_mem_pages.c). The
 * bytes themselves are still read from guest memory, and a draw's vertex size is checked against the descriptor in force.
 * Not kept: a list that calls another, or that makes an EFB copy, which ends a frame. A list whose pages change every
 * time is tried again only now and then. GC_GX_DLCACHE=0 turns it off.
 *
 * Nearest existing: gc_gx_texstore.c keeps textures by the same stamps. */
#include <windows.h>
#include <stdlib.h>
#include "gc_gx_dlcache.h"
#include "gc_gx_texstore.h"
#include "base.h"

#define LISTS 4096u
#define MOST 4096u /* commands of one list */
static GxDlist s_list[LISTS];
static GxDlist *s_build;
static u64 s_build_stamp, s_hits, s_splits, s_skipped;

const GxDlist *gx_dl_find(u32 offset, u32 size)
{
    static int on = -1;
    GxDlist *e = &s_list[(offset >> 5) * 2654435761u >> 20]; /* 12 bits: LISTS */
    s_build = NULL;
    if (on < 0) {
        char opt[2];
        on = !(GetEnvironmentVariableA("GC_GX_DLCACHE", opt, sizeof opt) == 1 && opt[0] == '0');
    }
    if (!on || !size) return NULL;
    int same = e->offset == offset && e->size == size;
    u64 stamp = gc_pages_stamp(offset, size);
    if (same && e->stamp == stamp) {
        if (gc_pages_check() && gx_tex_hash(gc_mem1 + offset, size) != e->hash)
            gc_stop("page_check", "a display list changed without its page being marked", offset);
        e->misses = 0;
        s_hits++;
        return e;
    }
    e->misses = same ? e->misses + 1u : 0u;
    e->offset = offset, e->size = size, e->stamp = 0, e->count = e->nops = 0;
    if (e->misses > 4u && e->misses % 32u) return s_skipped++, NULL;
    s_build = e, s_build_stamp = stamp;
    s_splits++;
    return NULL;
}

void gx_dl_add(const u8 *p, u32 at, u32 size)
{
    GxDlist *e = s_build;
    if (!e) return;
    if (p[0] == GX_NOP) {
        e->nops++;
        return;
    }
    if (e->count == e->room) {
        u32 room = e->room ? e->room * 2u : 32u;
        GxDlCommand *grown = room <= MOST ? (GxDlCommand *)realloc(e->command, room * sizeof *grown) : NULL;
        if (!grown) {
            s_build = NULL;
            return;
        }
        e->command = grown, e->room = room;
    }
    if (p[0] == GX_CALL_DL || (p[0] == GX_LOAD_BP && p[1] == 0x52u)) {
        s_build = NULL;
        return;
    }
    GxDlCommand *k = &e->command[e->count++];
    k->at = at, k->size = size, k->vertex = p[0] >= 0x80u ? gx_vertex_size(p[0] & 7u) : 0u;
}

void gx_dl_end(void)
{
    if (!s_build) return;
    s_build->hash = gc_pages_check() ? gx_tex_hash(gc_mem1 + s_build->offset, s_build->size) : 0u;
    s_build->stamp = s_build_stamp;
    s_build = NULL;
}

void gx_dl_report(void)
{
    port_log("gx display lists: %llu run from kept commands, %llu split, %llu not kept because they keep changing\n",
             (unsigned long long)s_hits, (unsigned long long)s_splits, (unsigned long long)s_skipped);
}
