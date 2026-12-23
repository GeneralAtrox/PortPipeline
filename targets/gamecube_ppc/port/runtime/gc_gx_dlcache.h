/* Display lists already split into commands (gc_gx_dlcache.c).
 * Nearest existing: gc_gx_fifo.c, which splits the stream each time it is read. */
#ifndef GC_GX_DLCACHE_H
#define GC_GX_DLCACHE_H
#include "gc_gx.h"

typedef struct GxDlCommand {
    u32 at, size; /* bytes into the list */
    u32 vertex;   /* a draw's vertex size when it was split: its length depends on it. 0: not a draw */
} GxDlCommand;

typedef struct GxDlist {
    u32 offset, size; /* in MEM1 */
    u32 count, room, nops, misses;
    u64 stamp;        /* its pages' (gc_pages_stamp); 0: nothing kept */
    u64 hash;         /* GC_PAGE_CHECK=1 only */
    GxDlCommand *command;
} GxDlist;

/* The list's commands if it is as it was, else NULL. Then the caller splits it itself and tells each command
 * (gx_dl_add, before running it) and the end (gx_dl_end) */
const GxDlist *gx_dl_find(u32 offset, u32 size);
void gx_dl_add(const u8 *p, u32 at, u32 size);
void gx_dl_end(void);
void gx_dl_report(void);
#endif
