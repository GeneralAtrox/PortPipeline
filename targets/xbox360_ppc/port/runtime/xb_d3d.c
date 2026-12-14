/* The host side of the XDK Direct3D library (port/games/<game>/boundary.json): the library is not translated, the game's calls into it land
 * here. Written entry by entry, from the stops: each case names the call that first needed it. The entries are anonymous in the
 * image (no symbols); a name below is the D3D9 call whose arguments the caller passes. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>   /* SRWLOCK: the game makes resources from more than one thread */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>      /* ldexpf: the half floats of made shaders' fetches (xb_d3d_th.h) */
#include "xb.h"
#include "xb_game.h"
#ifndef XB_D3D_FLOAT_OFFSET
#define XB_D3D_FLOAT_OFFSET 0x780u
#endif
#ifndef XB_D3D_FETCH_OFFSET
#define XB_D3D_FETCH_OFFSET 0x480u
#endif
#define XB_VERTEX_FETCH(stream) (XB_D3D_FETCH_OFFSET + 8u * (95u - (stream)))
#include "host.h"              /* host_data_folder: where made shaders with no converted copy are kept (xb_d3d_th.h) */
#include "xb_xenos_gamma.h"    /* gamma textures and the display's gamma ramp (xb_d3d_tex.h, xb_d3d_draw.h Swap) */
#include "xb_xenos_colour.h"   /* a render target's own exponent bias (xb_d3d_th.h th_target_bias) */
#ifdef XB_PROF_NOINLINE   /* gen_xbox.py with XB_PROF_NOINLINE=1, a profile build only: no function of this file is inlined by the compiler's choice, so a
                           * profile splits entry_draw into its helpers (the __forceinline readers, rd32 and the like, still are). Build it into a fresh --out:
                           * gen_xbox compiles a file again for its sources' times, not for a flag */
#pragma auto_inline(off)
#endif
#include "frame_capture.h"     /* g_fcap_on: the frame capture records stream 0 and the fetch constants (xb_d3d_th.h stream0_at) */

/* What the game asked the device to be (the D3DPRESENT_PARAMETERS it passed). The D3D11 device and swap chain are made from the
 * window the shared base provides, at the size the base's aspect option gives; this record is what the game believes. */
typedef struct { u32 width, height, format, back_buffers, depth_format, interval; } XbGpuMode;
static XbGpuMode s_mode;
static struct { u32 x, y, w, h; float zmin, zmax; } s_view;

/* A GPU resource the game made: the guest-side header it holds the pointer to, and the arguments it asked with. */
/* The first lines show the game's order of calls; after them a run at full speed writes no line per draw */
static int s_log_left = 3000;
#define D3D_LOG(...) do { if (s_log_left > 0 && s_log_left--) port_log(__VA_ARGS__); } while (0)

typedef struct { u32 guest; const char *kind; u32 arg[6]; u32 data, pitch, surface_base; int dirty, dying; } XbRes;   /* dying: released to zero, given back by res_drain */
/* Kameo holds over 4,000 resources across the Kingdom / Hut transition.
 * Grow in blocks so a loader thread never moves a pointer the renderer
 * holds. Each live header occupies at least 64 bytes of guest space. */
#define RES_BLOCK 2048u
static XbRes *s_res_blocks[(1ull << 32) / (64u * RES_BLOCK)];
static XbRes *res_slot(unsigned i)
{
    return &s_res_blocks[i / RES_BLOCK][i % RES_BLOCK];
}
static unsigned s_res_n;
static SRWLOCK s_res_lock = SRWLOCK_INIT;   /* a slot taken (make_res) or given back (res_drain); find_res reads without it, guest written last */

/* Full Auto queries every bound texture against hundreds of shaders and
 * surfaces. Index 64-byte kit headers by offset and page. Zero means no
 * header has ever used this bucket. A stale or colliding hint must still
 * match the current guest address, otherwise search the original table. */
static volatile LONG s_res_hint[16384];

static unsigned res_bucket(u32 guest)
{
    return ((guest >> 6) ^ (guest >> 16) * 0x9e37u) & 16383u;
}

static XbRes *find_res(u32 guest)
{
    unsigned i;
    if (!guest) return 0;   /* a slot given back holds 0 */
    unsigned hint = (unsigned)s_res_hint[res_bucket(guest)];
    if (!hint) return 0;
    if (res_slot(hint - 1)->guest == guest) return res_slot(hint - 1);
    for (i = 0; i < s_res_n; i++)
        if (res_slot(i)->guest == guest) return res_slot(i);
    return 0;
}
#define CB_RT_MARK 0x52544831u   /* in a kept SetRenderTarget's r5 (xb_d3d_cb.h): r6 and r7 hold the header's size and type as recorded */
static XbHostTex *s_target_host[4];   /* the host surface bound to each slot, as SetRenderTarget chose it (a replay may find the header re-described) */
static u32 s_target[4], s_depth, s_texture[XB_TEX_SLOTS], s_bound_decl, s_bound_vs, s_bound_ps, s_indices;
static u32 s_resolved_ring[16];   /* the last 16 Resolve destinations (not depth), newest at s_resolved_at - 1: Swap shows the one over the front buffer's memory */
static unsigned s_resolved_at;
static u32 s_last_resolved;                                                                 /* the texture the last Resolve copied into */
static u32 s_vs_container, s_ps_container;                                                  /* the compiled containers the bound shaders were made from */
static struct { u32 buffer, offset, stride; } s_stream[16];                                 /* the vertex buffer on each stream */

/* The viewport in s_view to the host and to the device. The library keeps it in the device as six floats at +0x3168 (x, y, width, height, min z,
 * max z), and game code reads it there: Too Human's full-screen passes (82990808, into 8298ffa8) scale their corners by 2 / width and 2 / height
 * from it. Left at zero, every corner was infinite, the post passes drew nothing and the title, menu and game showed black (MAGNUS, 2026-11-06) */
static void view_to_device(u32 dev, const float *f)
{
    u32 k, w;
#ifdef XB_DEV_VIEWPORT
    const u32 offset = XB_DEV_VIEWPORT;
#else
    const u32 offset = 0x3168u;
#endif
    if (dev)
        for (k = 0; k < 6; k++) memcpy(&w, &f[k], 4), wr32(dev + offset + 4u * k, w);
}

static void view_apply(u32 dev)
{
    float f[6] = {(float)s_view.x, (float)s_view.y, (float)s_view.w, (float)s_view.h, s_view.zmin, s_view.zmax};
    view_to_device(dev, f);
    xb_gpu_viewport(f[0], f[1], f[2], f[3], f[4], f[5]);
}

/* The host texture standing for a guest header the game made (xb_gpu.c makes it on first use). 10 is the host's 16-bit float RGBA: the console's
 * targets hold colours over 1 (Too Human draws its scene bright and scales it down by the resolve's exponent bias), which 8-bit RGBA clipped to white */
#include "xb_d3d_hdr.h"   /* header_decode */
int xb_d3d_texture_format(u32 header) { return (int)(rd32(header + HDR_BASE) & 63u); }
#include "xb_d3d_upload.h"
/* Before a draw: what each sampler reads. A texture the game filled comes from guest memory at its own size; any other is the host surface a resolve copied into. */
static unsigned s_frame;
unsigned xb_frame_number(void) { return s_frame; }

#include "xb_d3d_watch.h"
/* Each thread's own: a BeginVertices is drawn at its thread's next call (begin_flush). Shared until 2026-11-13, the next call of any thread drew it,
 * on that thread with that thread's device copy and words, while the thread that began it went on setting state */
static __declspec(thread) u32 s_begin_data;
static __declspec(thread) unsigned s_begin_prim, s_begin_n, s_begin_stride;
static __declspec(thread) u32 s_begin_index;   /* BeginIndexedVertices (829fc6f0): its 16-bit indices, 0 for BeginVertices */
static __declspec(thread) unsigned s_begin_icount, s_begin_iwide;   /* s_begin_iwide: its indices are 32-bit (Full Auto's 82314e98 with format 1) */
static __declspec(thread) int s_begin_pending;   /* a BeginVertices with no EndVertices call: drawn at the next Direct3D or state call (see 829fc210) */
static __declspec(thread) u32 s_begin_decl, s_draw_decl;   /* the device's declaration slot when it began, which the game clears before that call (829a6424); given to the draw */

static void stage_dump(const char *name, u64 guest, int plain)
{
    /* the environment read once: getenv on every stage of every draw cost 2.4 ms a gameplay frame in strlen (PERF_CALLERS, 2026-11-14) */
    static const char *s_dir, *s_at, *s_from, *s_every;
    static volatile long s_read;
    const char *dir, *at, *from;
    static unsigned serial;
    char path[260];
    if (!s_read) s_dir = getenv("XB_DUMP"), s_at = getenv("XB_DUMP_STAGES"), s_from = getenv("XB_DUMP_STAGES_FROM"), s_every = getenv("XB_DUMP_STAGES_EVERY"), s_read = 1;
    dir = s_dir, at = s_at;
    from = s_from;   /* every stage from this one on, and every Resolve: the end of a frame, where its passes meet */
    if (!dir || !at) return;
    for (; at && (unsigned)atoi(at) != s_frame; at = strchr(at, ',') ? strchr(at, ',') + 1 : NULL) {}   /* XB_DUMP_STAGES: a frame or a list of them */
    if (!at) return;
    if (serial++ % (s_every ? atoi(s_every) | 1 : 1) && strncmp(name, "after_resolve", 13) &&
        (!from || serial - 1 < (unsigned)atoi(from))) return;   /* every Nth: a menu frame has 1,200 draws */
    sprintf_s(path, sizeof path, "%s/stage_%03u_%s_%08x.bmp", dir, serial - 1, name, (u32)guest);
    xb_gpu_dump(plain ? xb_gpu_tex_plain(guest, 0, 0) : host_tex((u32)guest, 0), path);
}

#include "xb_d3d_tex.h"

#include "xb_d3d_submit.h"

/* The vertices at p go to the host: the game's vertex element k feeds the shader's fetch k (the library patches the fetch constant from the
 * declaration); each element is converted to the shader's float4 input, missing components 0,0,0,1 */
/* XB_DIAG_EDRAM=frame[,frame...], a diagnostic (a name and an offset, fog+1, counts from the scene marker's latest start, as XB_DUMP_AT): in those frames, each draw whose render targets, depth surface, pixel shader or colour write masks
 * (render states 212..224) differ from the draw before, every Resolve with its source, and each surface header's first twelve words once a frame (+0x1c is
 * RB_COLOR_INFO or RB_DEPTH_INFO: bits 0..11 the EDRAM base in tiles), at most 800 lines: which targets share on-chip memory, and what each pass writes */
static unsigned edram_diag_n;
static int edram_diag(void)
{
    static u32 fr[8];
    static char rel[8];
    static int nfr = -1;
    int i;
    if (nfr < 0) {
        const char *e = getenv("XB_DIAG_EDRAM");
        nfr = 0;
        while (e && *e && nfr < 8) {
            rel[nfr] = 0;
            while (*e && *e != ',' && *e != '+' && !(*e >= '0' && *e <= '9')) e++, rel[nfr] = 1;
            if (*e == '+') e++;
            fr[nfr++] = (u32)strtoul(e, (char **)&e, 10);
            if (*e == ',') e++; else break;
        }
    }
    for (i = 0; i < nfr; i++)
        if (rel[i] ? xb_mark_frame() != ~0u && s_frame == xb_mark_frame() + fr[i] : s_frame == fr[i]) return edram_diag_n < 800u;
    return 0;
}

static void edram_diag_header(u32 h)
{
    static u32 seen[32], seen_frame;
    unsigned i;
    if (!h) return;
    if (seen_frame != s_frame + 1u) memset(seen, 0, sizeof seen), seen_frame = s_frame + 1u;
    for (i = 0; i < 32 && seen[i] && seen[i] != h; i++) {}
    if (i == 32 || seen[i]) return;
    seen[i] = h, edram_diag_n++;
    port_log("diag edram frame %u header %08x: words %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x; +0x1c base %u tiles, format %u\n", s_frame, h,
             rd32(h), rd32(h + 4), rd32(h + 8), rd32(h + 12), rd32(h + 16), rd32(h + 20), rd32(h + 24), rd32(h + 28), rd32(h + 32), rd32(h + 36), rd32(h + 40),
             rd32(h + 44), rd32(h + 0x1c) & 0xfffu, (rd32(h + 0x1c) >> 16) & 15u);
}

/* The scene marker: the frame a chosen pixel shader starts to be drawn, so runs whose loading times differ (fixed-clock runs do: the same frame can be
 * the loading screen in one and the flight in another) and the kit and Xenia are compared at one scene, not one frame number. The game's XB_MARK_PS
 * (xb_game.h; Too Human's fog pass) or XB_MARK=key; XB_MARK=0 none. A start is a draw after 30 frames without one; each is logged, and XB_DUMP_AT
 * and XB_DIAG_PS count from the latest */
static unsigned s_mark_at, s_mark_last, s_mark_n;
unsigned xb_mark_frame(void) { return s_mark_n ? s_mark_at : ~0u; }
static void mark_draw(void)
{
    static int got;
    static u32 key;
    if (!got) {
        const char *e = getenv("XB_MARK");
        got = 1;
#ifdef XB_MARK_PS
        key = XB_MARK_PS;
#endif
        if (e) key = (u32)strtoul(e, 0, 16);
    }
    if (!key || s_ps_container != key) return;
    if (!s_mark_n || s_frame > s_mark_last + 30) {
        s_mark_at = s_frame, s_mark_n++;
        if (s_mark_n <= 50) port_log("scene marker %u: pixel shader %08x drawn from frame %u\n", s_mark_n, key, s_frame);
    }
    s_mark_last = s_frame;
}

static void edram_diag_draw(void)
{
    static u32 last[10];
    static unsigned draws;
    u32 k[10];
    unsigned i;
    draws++;
    if (!edram_diag()) return;
    k[0] = s_target[0], k[1] = s_target[1], k[2] = s_target[2], k[3] = s_target[3], k[4] = s_depth, k[5] = s_ps_container;
    k[6] = xb_rs(212), k[7] = xb_rs(216), k[8] = xb_rs(220), k[9] = xb_rs(224);
    if (!memcmp(k, last, sizeof k)) return;
    memcpy(last, k, sizeof k), edram_diag_n++;
    port_log("diag edram frame %u draw %u: targets %08x %08x %08x %08x, depth %08x, ps %08x, write masks %x %x %x %x, blend %u (%u %u), z %u func %u write %u\n", s_frame, draws,
             k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8], k[9], xb_rs(60), xb_rs(72), xb_rs(76), xb_rs(40), xb_rs(44), xb_rs(48));
    for (i = 0; i < 5; i++) edram_diag_header(k[i]);
}

static void draw_constants(const XbShader *vs)
{
    if (s_fetch_dev) constants_for_draw(vs);   /* XB_CONST_USE: the registers the draw's shaders read (xb_d3d_cuse.h) */
#if defined(XB_D3D_HEADERS_2417) || defined(XB_D3D_BOOL_OFFSET)
    if (s_fetch_dev) {
        #ifdef XB_D3D_BOOL_OFFSET
        const u32 offset = XB_D3D_BOOL_OFFSET;
        #else
        const u32 offset = 0x2780u;
        #endif
        u32 words[8];
        for (unsigned k = 0; k < 8; k++) words[k] = rd32(s_fetch_dev + offset + 4u * k);
        xb_gpu_bool_constants(words);
    }
#endif
}

static void draw_vertices(unsigned prim, unsigned n, u32 p, u32 stride)
{
    LONG64 t0;
    static XbDecl empty_decl;
    XbDecl *d;
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
    XbDecl mapped;
#endif
    const XbShader *vs = xb_shader_find(s_vs_container);
    float *v = NULL;
    unsigned k, nat;
    unsigned long long key;
    int kept, hit = 0;
    void **vb = 0, **ib = 0;   /* where the kept vertices' host buffer stays (vcache), and a unique draw's index buffer */
    if (xb_gpu_draw_nothing()) return;   /* no pixel shader, z off: before its vertices are read */
    if (!made_shaders_converted()) return;
    d = vs && !vs->n_inputs ? &empty_decl : draw_decl(vs, p, stride);
    if (!d) return;
    nat = vs->n_inputs;
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
    if (d != &s_from_fetch && vs->fetch_semantics[0]) {
        mapped.n = nat;
        for (k = 0; k < nat; k++) {
            unsigned e;
            for (e = 0; e < d->n; e++)
                if (1u + (d->el[e].usage | (d->el[e].index << 4)) == vs->fetch_semantics[k]) break;
            if (e < d->n) mapped.el[k] = d->el[e];
            else memset(&mapped.el[k], 0, sizeof mapped.el[k]), mapped.el[k].type = 0xffu;
#ifdef XB_GUEST_VERTEX_DECL
            if (e < d->n) mapped.el[k].type = guest_fetch_type(vs, k, mapped.el[k].type);
#endif
        }
        d = &mapped;
    }
#endif
    if (nat > d->n) xb_stop("d3d_draw", "the shader fetches more vertex inputs than the declaration has", nat);
    if (prim != 1 && prim != 8 && prim != 13 && prim != 4 && prim != 6 && prim != 5 && prim != 3) xb_stop("d3d_draw", "a primitive type the host has no case for", prim);
    s_draw_n = n, s_draw_inputs = nat, s_draw_prim = prim, s_part_draws++, s_part_verts += n, t0 = PART_START(PART_CONVERT);
    s_vr_key = 0;
#ifdef XB_STREAM_VERTEX_MIN
    /* PQ2's changing sprite batches fill the 512 MB cache every ~2500 frames.
     * Stream them through vtx_out's pool instead of sweeping all old buffers. */
    if (n >= XB_STREAM_VERTEX_MIN) key = 0;
    else
#endif
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
    if (vs->fetch_divisor) key = v7_key_div(d, n, nat, vs->fetch_divisor, vs->fetch_quotient);   /* a particle mesh (xb_d3d_v2417.h) */
    else
#endif
        key = vtx_old() ? vcache_key(d, n, nat, p, stride) : vcache_key_fast(d, n, nat, p, stride);
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
    if (key && !vs->fetch_divisor) key = v7_key(key, d, n, nat);   /* the declaration's other streams' bytes in the key (xb_d3d_v2417.h), else 0 */
#endif
    if (key && s_vr_key) key = vrows_key(s_vr_key);   /* XB_VTX_REUSE: a palette draw by the rows it read (xb_d3d_vconv.h) */
    if (key && vtx_unique_on() && (prim == 4 || prim == 6)) key = vc_mix(key, 0x756e6971ull << 32 | prim) | 1u;   /* XB_VTX_UNIQUE: kept apart from a quad list's or fan's */
    if (key && s_strip.active) {
        /* Gathered vertices can be identical for different restart positions. */
        key = vc_mix(vc_mix(key, 0x100000000ull | s_strip.cut), vc_span(s_strip.at, n * (s_strip.wide ? 4u : 2u))) | 1u;
    }
    s_vu.nu = 0, s_vu.at = 0;   /* one row an entry, unless vconv_planned or the cache says it has distinct rows */
    if ((kept = key && (v = vcache_find(key, n, nat, &vb, &ib, &s_vu.nu, &s_vu.at)) != 0)) { hit = 1; goto converted; }   /* made from the same before */
    v = vtx_out(n, nat, key != 0), vkeep_begin(key, n, nat);   /* every byte is written by the conversion (xb_d3d_vconv.h vtx_out) */
    if (s_vr_key) vrows_begin(nat);
    if (vtx_old() || (d == &s_from_fetch ? !vtx_convert_fast(n, nat, p, stride, v) : !vtx_convert_2417(d, n, nat, p, stride, v))) {   /* the per-draw plan, else the old loop */
        if (s_lazy.n) lazy_gather();   /* an indexed draw's vertices, read only now that they must be converted */
        vtx_convert_old(d, n, nat, p, stride, v);
    }
    if (s_vr_key && !vrows_note(nat)) key = 0;   /* rows not known before, or read outside them: not kept this time */
    s_vc_conv += n, kept = key && vcache_keep(key, n, nat, v, s_vu.nu, s_vu.at);
    if (!kept) *(key ? &s_vc_full : &s_vc_nokey) += n;
converted:
    if (vtx_check_on()) vtx_check_draw(d, n, nat, p, stride, v, hit);   /* XB_VTX_CHECK=1: these bytes against a fresh conversion by the old loop */
    if (vtx_stats_on()) vtx_stats_draw(d, n, nat, key, kept, hit);   /* XB_VTX_STATS=1: the cache's hits and misses every 50 frames */
    D3D_LOG("d3d draw vs %08x ps %08x, target %08x, viewport %ux%u, vte off %u, blend %u %u %u, attr 2 %g %g %g %g, first vertex %g %g %g %g | %g %g %g %g | %g %g %g %g\n", s_vs_container, s_ps_container, s_target[0], s_view.w, s_view.h, xb_rs(304), xb_rs(60), xb_rs(72), xb_rs(76),
            nat > 2 ? v[8] : 0, nat > 2 ? v[9] : 0, nat > 2 ? v[10] : 0, nat > 2 ? v[11] : 0, v[0], v[1], v[2], v[3], nat > 1 ? v[4] : 0, nat > 1 ? v[5] : 0, nat > 1 ? v[6] : 0, nat > 1 ? v[7] : 0,
            n > 1 ? v[nat * 4] : 0, n > 1 ? v[nat * 4 + 1] : 0, n > 2 ? v[nat * 8] : 0, n > 2 ? v[nat * 8 + 1] : 0);
    D3D_LOG("d3d DrawVerticesUP prim %u, %u vertices, stride %u, %u inputs\n", prim, n, stride, nat);
    {   /* XB_DIAG_VTX=<pixel shader key> (bring-up): the first 6 draws with that pixel shader log their vertices as converted, every input, up to 8 vertices,
         * and the guest words they came from (Too Human's post pass fea9caac, P1) */
        static int on = -1, said;
        static u32 diag_key;
        if (on < 0) { const char *e = getenv("XB_DIAG_VTX"); on = e && *e; diag_key = on ? (u32)strtoul(e, 0, 16) : 0; }
        if (on && s_ps_container == diag_key && said < 6) {
            unsigned q, a;
            said++;
            port_log("diag vtx frame %u: vs %08x ps %08x prim %u, %u vertices, stride %u, %u inputs, from %08x:", s_frame, s_vs_container, s_ps_container, prim, n, stride, nat, p);
            for (q = 0; q < n && q < 8; q++) {
                port_log(" |");
                for (a = 0; a < nat; a++) port_log(" (%g %g %g %g)", v[(q * nat + a) * 4], v[(q * nat + a) * 4 + 1], v[(q * nat + a) * 4 + 2], v[(q * nat + a) * 4 + 3]);
            }
            port_log("\n   guest words:");
            for (q = 0; p && stride && q < (n < 3 ? n : 3) * stride / 4 && q < 24; q++) port_log(" %08x", rd32(p + 4 * q));
            port_log("\n");
        }
    }
    PART_END(PART_CONVERT, t0), t0 = PART_START(PART_TEXTURES);
    textures_for_draw(vs);
    PART_END(PART_TEXTURES, t0), t0 = PART_START(PART_CONSTANTS);
    draw_constants(vs);
    PART_END(PART_CONSTANTS, t0), t0 = PART_START(PART_HOST);
    edram_diag_draw();
    mark_draw();
    if (vs->memexport) {
        if (prim == 5 || prim == 13 || s_strip.active)
            xb_stop("d3d_memexport", "vertex exports require an unexpanded primitive", prim);
        xb_gpu_memexport_indices(s_vfirst, s_vindex);
    }
    if (prim == 13) {   /* a quad list (first stop the UI library), two triangles each: the host has no quads */
        unsigned q, nq = n / 4, sz = nat * 4;
        float *t = (float *)malloc((size_t)nq * 6 * sz * sizeof(float));
        static const unsigned char corner[6] = {0, 1, 2, 0, 2, 3};
        for (q = 0; q < nq; q++)
            for (k = 0; k < 6; k++) memcpy(t + (q * 6 + k) * sz, v + (q * 4 + corner[k]) * sz, sz * sizeof(float));
        xb_gpu_draw(4, nq * 6, nat, t);
        free(t);
    } else if (prim == 5) {   /* a triangle fan (first stop at frame 635): triangles 0, i, i+1, the host has no fans */
        unsigned f, nf = n > 2 ? n - 2 : 0, sz = nat * 4;
        float *t = (float *)malloc(((size_t)nf * 3 + 1) * sz * sizeof(float));
        for (f = 0; f < nf; f++) {
            memcpy(t + (f * 3) * sz, v, sz * sizeof(float));
            memcpy(t + (f * 3 + 1) * sz, v + (f + 1) * sz, sz * sizeof(float));
            memcpy(t + (f * 3 + 2) * sz, v + (f + 2) * sz, sz * sizeof(float));
        }
        if (nf) xb_gpu_draw(4, nf * 3, nat, t);
        free(t);
    } else if (s_strip.active) {
        u32 count;
        const u32 *tri = strip_triangles(n, s_vu.nu ? s_vu.at : 0, &count);
        if (count) xb_gpu_draw_indexed(4, s_vu.nu ? s_vu.nu : n, nat, v, count, tri, kept && xb_draw_fast() ? vb : 0, kept && xb_draw_fast() ? ib : 0);
    } else if (s_vu.nu)   /* XB_VTX_UNIQUE: the distinct rows, each entry by its row's index */
        xb_gpu_draw_indexed(prim, s_vu.nu, nat, v, n, s_vu.at, kept && xb_draw_fast() ? vb : 0, kept && xb_draw_fast() ? ib : 0);
    else
        xb_gpu_draw_kept(prim, n, nat, v, kept && xb_draw_fast() ? vb : 0);
    PART_END(PART_HOST, t0), s_part_now = 0;
    stage_dump("after_draw", s_target[0], 0);
    if (!kept) vtx_out_done(v);
}
#include "xb_d3d_resolve.h"
#include "xb_d3d_edram.h"   /* XB_EDRAM: colour targets keyed by their EDRAM tiles */
#include "xb_d3d_res.h"
#include "xb_d3d_draw.h"
#include "xb_d3d_cb.h"
#include "xb_d3d_old.h"   /* entries of older XDK builds (Full Auto) */

#include "xb_d3d_entry.h"
