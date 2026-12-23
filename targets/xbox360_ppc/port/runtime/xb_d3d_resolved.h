/* xb_d3d_tex.h, the host copies Resolve made, found again by the memory a fetch names (one translation unit with xb_d3d.c, for its state;
 * here for the 400-line cap) */

/* Every Resolve's destination by the memory its fetch constant names (+0x20, as a fetch slot's second word): the host's Resolve copies into the host
 * texture of that header and writes no guest memory, so a texture the game samples there is that host copy. Too Human renders its frame to textures
 * (the composite into 4047f9e4, then a copy into the front buffer's target) and every frame read the empty memory: black. The hash of the first 4 KB
 * at the Resolve tells when the game has put other data there since */
typedef enum { RESOLVED_COLOUR, RESOLVED_DEPTH, RESOLVED_SCALAR, RESOLVED_CUBE, RESOLVED_FACE } ResolvedBacking;
typedef struct {
    u32 base, header;
    unsigned long long sum;
    ResolvedBacking backing;
    unsigned size, format, face, level;
    XbHostTexId host;   /* the copy itself, for a 2D backing (colour, depth, scalar); a cube's is found by header alone, never read */
} ResolvedTexture;
static ResolvedTexture s_resolved_mem[128];
static unsigned s_resolved_mem_next;
static volatile LONG s_resolved_gen;               /* Resolves noted so far, and whether the last look below met one's memory (xb_d3d_texmemo.h) */
static __declspec(thread) int t_tex_resolved;

/* XB_DIAG_RESOLVE=frame, a diagnostic: every Resolve's destination header and memory, and every fetch that finds a Resolve's host copy, in that frame and
 * the next, at most 600 lines: which copy each pass samples */
static int resolve_diag(void)
{
    static long from = -2;
    static unsigned n;
    unsigned f;
    if (from == -2) { const char *e = getenv("XB_DIAG_RESOLVE"); from = e ? atol(e) : -1; }
    if (from < 0) return 0;
    f = xb_frame_number();
    return f >= (unsigned)from && f < (unsigned)from + 2u && n++ < 600u;
}

static unsigned long long resolved_sum(u32 base)
{
    u32 g = base | 0x20000000u;
    return guest_readable(g, 0x1000u) ? geometry_hash(g, 0x1000u) : 0ull;   /* the same hash, kept while no byte of the 4 KB is written (XB_HASH_KEPT) */
}

/* XB_ENDTILING_NOTE: see EndTiling (xb_d3d_res.h); on unless set to 0 */
static int endtiling_note(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_ENDTILING_NOTE"); on = !(e && e[0] == '0'); }
    return on;
}

static void resolved_store(ResolvedTexture entry)
{
    unsigned k, at = ~0u;
    static int said;
    if (!entry.base) return;
    if (said++ < 6) port_log("d3d Resolve into %08x: its memory %08x, kept for the textures sampled there\n", entry.header, entry.base);
    for (k = 0; k < 128u; k++) {
        ResolvedTexture *old = &s_resolved_mem[k];
        if (old->base != entry.base) continue;
        if ((old->backing == entry.backing && old->size == entry.size) ||
            (entry.backing < RESOLVED_CUBE && old->backing < RESOLVED_CUBE)) at = k;
        else if ((entry.backing < RESOLVED_CUBE) != (old->backing < RESOLVED_CUBE)) old->base = 0;
    }
    if (at == ~0u) at = s_resolved_mem_next++ & 127u;
    entry.sum = resolved_sum(entry.base);
    resolve_note_page(entry.base), s_resolved_mem[at] = entry;
    InterlockedIncrement(&s_resolved_gen);
    if (resolve_diag()) port_log("diag resolve frame %u: into %08x, memory %08x, face %u level %u size %u\n",
                                 xb_frame_number(), entry.header, entry.base, entry.face, entry.level, entry.size);
}

/* The header is read here, while the Resolve that names it runs, and not again: the game may free or reuse it while the memory still holds the
 * copy. Kameo writes fresh headers into its command buffers every frame; a later fetch that decoded the old one again met zeros or other data
 * there and stopped the game (d3d_resource) */
static void resolved_note(u32 header, ResolvedBacking backing)
{
    ResolvedTexture entry = {0};
    entry.base = rd32(header + HDR_BASE) & 0x1ffff000u;
    entry.header = header;
    entry.backing = backing;
    if (!entry.base) return;
    entry.host = host_tex_id(header, backing != RESOLVED_COLOUR);
    resolved_store(entry);
}

#include "xb_d3d_cube_layout.h"

/* XB_ZVIEW_COLOUR=1 brings back the old binding; unset or 0 (the default since 2026-11-14), a fetch in a depth format (22 k_24_8, 23 k_24_8_FLOAT)
 * over memory a colour Resolve copied last is not given that colour copy. Too Human's title and menu fog pass (vertex shader f425d113, pixel shader
 * fb4b1c78) reads its slot 0 as the scene's depth, 24_8_FLOAT at 019c8000, where each frame the game resolves render target 0 right after clearing
 * it to white (Resolve flags 100 into 4046f9b0, then flags 0 into 4046f9e4, both over 019c8000). The host's copy of that is white, depth 1
 * everywhere: the fog covered the whole frame, flat pale blue on the title and grey on the menu. Whether it was bound turned on the 4 KB hash below,
 * which other writes to that memory change in some runs and not in others: 2 title runs in 8 at vblank 280 (a test laptop, 2026-11-14). The slot is left
 * unbound now, as in the runs that looked right and the live pictures; the console gives the pass the real depth, which the host does not copy yet
 * (XB_DEPTH_RESOLVE, an experiment) */
static int zview_colour(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_ZVIEW_COLOUR"); on = e && e[0] == '1'; }
    return on;
}

/* XB_ZVIEW_FORCE_BOUND=1, a diagnostic that never ships on: a depth-format fetch over a colour Resolve's copy skips the 4 KB written-since check, so
 * the copy is found every time (a fetch of another format that finds the memory written since gets no copy, as before, but no longer drops the
 * record, which the fog pass's own fetch then missed); with XB_ZVIEW_COLOUR=1 it is then bound every time (the pale-blue title frame on demand),
 * without it refused */
static int zview_force(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_ZVIEW_FORCE_BOUND"); on = e && e[0] == '1'; }
    return on;
}

/* Each depth-format fetch over a colour copy, by its draw's shaders: the first time a pair meets one it is logged with the running count, so a
 * run's log names every draw that loses (or, under XB_ZVIEW_COLOUR=1, is given) a colour copy */
static void zview_note(unsigned slot, u32 base, u32 fmt, u32 header, int bound)
{
    static u32 pairs[64][2];
    static unsigned npairs, total;
    unsigned k;
    total++;
    for (k = 0; k < npairs; k++)
        if (pairs[k][0] == s_vs_container && pairs[k][1] == s_ps_container) break;
    if (k == npairs && npairs < 64) {
        pairs[npairs][0] = s_vs_container, pairs[npairs][1] = s_ps_container, npairs++;
        port_log("d3d zview frame %u: vs %08x ps %08x, fetch slot %u at %08x, depth format %u over the colour copy Resolve made into %08x: %s (pair %u, %u such fetches so far)\n",
                 xb_frame_number(), s_vs_container, s_ps_container, slot, base, fmt, header, bound ? "bound (XB_ZVIEW_COLOUR=1)" : "left unbound", npairs, total);
    }
    if (!(total % 500u)) port_log("d3d zview: %u depth-format fetches over colour copies so far, %u shader pairs\n", total, npairs);
}

static XbHostTex *resolved_texture(unsigned slot, u32 base, u32 fmt, u32 dim, u32 w, u32 h)
{
    unsigned k, limit = resolve_never_seen(base) ? 0u : 128u;
    static int said;
    for (k = 0; k < limit; k++)
        if (s_resolved_mem[k].base == base) {
            ResolvedTexture *entry = &s_resolved_mem[k];
            t_tex_resolved = 1;
            if (entry->backing == RESOLVED_CUBE && (dim != 3 || !xb_cube_on())) continue;
            if (entry->backing == RESOLVED_FACE &&
                (dim != 1 || entry->format != fmt || entry->size != w || w != h || !xb_cube_on())) continue;
            if (dim == 3 && xb_cube_on() && entry->backing != RESOLVED_CUBE) continue;
            if (!((fmt == 22 || fmt == 23) && zview_force()) && s_resolved_mem[k].sum != resolved_sum(base)) { if (resolve_diag()) port_log("diag fetch frame %u: slot %u at %08x, written since the Resolve into %08x: the game's own\n", xb_frame_number(), slot, base, s_resolved_mem[k].header); if (!zview_force()) s_resolved_mem[k].base = 0; return 0; }   /* written since: a texture of the game's own (kept under XB_ZVIEW_FORCE_BOUND) */
            if (entry->backing == RESOLVED_CUBE) return xb_gpu_resolved_cube(entry->header);
            if (entry->backing == RESOLVED_FACE) {
                if (resolve_diag()) port_log("diag fetch frame %u: slot %u at %08x, cube %08x face %u level %u\n",
                                             xb_frame_number(), slot, base, entry->header, entry->face, entry->level);
                return xb_gpu_resolved_face(entry->header, entry->face, entry->level);
            }
            if ((fmt == 22 || fmt == 23) && s_resolved_mem[k].backing != RESOLVED_DEPTH) {
                zview_note(slot, base, fmt, s_resolved_mem[k].header, zview_colour());
                if (!zview_colour()) return 0;
            }
            if (said++ < 8) port_log("d3d texture in fetch slot %u at %08x: the host copy Resolve made into %08x\n", slot, base, s_resolved_mem[k].header);
            if (resolve_diag()) {   /* the copy's host size and the draw's shaders: which pass binds which copy */
                XbHostTex *hc = host_tex_of(&entry->host);
                port_log("diag fetch frame %u: slot %u at %08x, the host copy of %08x (%ux%u), vs %08x ps %08x\n", xb_frame_number(), slot, base,
                         s_resolved_mem[k].header, hc ? xb_gpu_tex_w(hc) : 0, hc ? xb_gpu_tex_h(hc) : 0, s_vs_container, s_ps_container);
            }
            return host_tex_of(&entry->host);   /* a depth copy: its R32F texture */
        }
    return 0;
}
