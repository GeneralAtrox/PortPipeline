/* XB_DRAW_REUSE (on by default, =0 off). Keep scratch storage and loop invariants only. Never
 * infer that guest data or a converted row is unchanged from its address. */
#include <stddef.h>
static int draw_reuse(void)
{
    static __declspec(thread) int on = -1;
    if (on < 0) {
        static LONG said;
        const char *e = getenv("XB_DRAW_REUSE");
        on = !(e && e[0] == '0');
        if (on && !InterlockedExchange(&said, 1)) port_log("draw reuse: enabled\n");
    }
    return on;
}

/* Only resolved_store publishes a nonzero base. Remember pages ever
 * resolved. Aliases, evictions and invalidations can only add extra scans.
 * Mark before publishing. Never clear a bit, even across frame boundaries. */
static volatile LONG s_resolved_pages[4096];
static void resolve_note_page(u32 base)
{
    if (draw_reuse()) InterlockedOr(&s_resolved_pages[(base >> 17) & 4095u], (LONG)(1u << ((base >> 12) & 31u)));
}

static int resolve_never_seen(u32 base)
{
    return base && draw_reuse() && !((u32)s_resolved_pages[(base >> 17) & 4095u] & (1u << ((base >> 12) & 31u)));
}

/* The existing unkeyed vertex pool stays separate. Recycle exact sizes
 * evicted from the vertex cache. These remain ordinary malloc blocks so
 * a failed insertion and a cancelled draw can still use free directly.
 * Never hold this lock while calling the heap, the cache or the driver. */
/* XB_VC_RECYCLE (on by default, =0 off): the vertex cache gives up each frame what the last two frames did not draw (xb_d3d_vtx_cache.h), and this pool
 * keeps exact sizes up to 8 MB, 128 MB in all, so a skinned mesh converted again every frame takes the block its last conversion left. Too Human
 * converts about 17 MB of rows a frame and kept them until the cache's 512 MB budget: malloc and free went to the kernel, 0.64 ms a frame of its
 * render thread (2026-12-20). Only blocks change hands, never their contents: a block is written whole by the conversion that takes it */
static int vc_recycle(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("XB_VC_RECYCLE");
        on = !(e && e[0] == '0');
        if (on) port_log("vertex blocks: recycled each frame (XB_VC_RECYCLE)\n");
    }
    return on;
}
#define DRAW_POOL_LIMIT (vc_recycle() ? (128u << 20) : (32u << 20))
#define DRAW_POOL_BIG (vc_recycle() ? (8u << 20) : (1u << 20))
static SRWLOCK s_draw_lock = SRWLOCK_INIT;
static struct { void *p; size_t bytes; } s_draw_pool[4096];
static size_t s_draw_bytes;

static void *draw_exchange(void *p, size_t bytes)
{
    u32 start = ((u32)bytes * 2654435761u) >> 20;
    AcquireSRWLockExclusive(&s_draw_lock);
    for (u32 j = 0; j < 8; ++j) {
        u32 i = (start + j) & 4095u;
        if (!p && s_draw_pool[i].p && s_draw_pool[i].bytes == bytes) {
            p = s_draw_pool[i].p;
            s_draw_pool[i].p = NULL;
            s_draw_bytes -= bytes;
            break;
        }
        if (p && !s_draw_pool[i].p && s_draw_bytes + bytes <= DRAW_POOL_LIMIT) {
            s_draw_pool[i].p = p;
            s_draw_pool[i].bytes = bytes;
            s_draw_bytes += bytes;
            p = NULL;
            break;
        }
    }
    ReleaseSRWLockExclusive(&s_draw_lock);
    return p;
}

static void *draw_alloc(size_t bytes)
{
    void *p = (draw_reuse() || vc_recycle()) && bytes <= DRAW_POOL_BIG ? draw_exchange(NULL, bytes) : NULL;
    return p ? p : malloc(bytes);
}

static void draw_release(void *p, size_t bytes)
{
    if (p && (draw_reuse() || vc_recycle()) && bytes <= DRAW_POOL_BIG) p = draw_exchange(p, bytes);
    if (p) free(p);
}
