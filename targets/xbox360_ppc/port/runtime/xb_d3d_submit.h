/* Texture bindings, display mode and vertex conversion helpers. Included by xb_d3d.c for the device state. */
/* XB_DIAG_UNBOUND=frame (bring-up): in that frame, each draw's fetch slots 0..3 that get no texture are logged with the draw's shaders, the fetch
 * constant's words and fields, and whether its memory is a Resolve's destination the kit holds a copy of (and whether that memory was written since):
 * what a post pass's empty slot names (the intro's depth-of-field composite f625a666 and fog pass f9fd4dd1 read slot 0 as depth). At most 400 lines */
static void unbound_diag(unsigned i)
{
    static long at = -2;
    static unsigned n;
    unsigned k;
    u32 f0, f1, f2, f3, f5, base;
    char st[160];
    if (at == -2) { const char *e = getenv("XB_DIAG_UNBOUND"); at = e ? atol(e) : -1; }
    if (at < 0 || xb_frame_number() != (unsigned)at || n >= 400u || i >= 4u || !xb_slot_fetch_w05[i][2]) return;
    f0 = xb_slot_fetch_w05[i][0], f1 = xb_slot_fetch[i][0], f2 = xb_slot_fetch[i][1], f3 = xb_slot_fetch[i][2], f5 = xb_slot_fetch_w05[i][1];
    base = f1 & 0x1ffff000u;
    for (k = 0; k < 128u; k++)
        if (base && s_resolved_mem[k].base == base) break;
    if (k < 128u)
        sprintf_s(st, sizeof st, "a Resolve's destination (into %08x, %s copy, %s since)", s_resolved_mem[k].header, s_resolved_mem[k].backing == RESOLVED_DEPTH ? "depth" : "colour",
                  s_resolved_mem[k].sum != resolved_sum(base) ? "written" : "not written");
    else
        sprintf_s(st, sizeof st, "no Resolve's destination the kit holds");
    n++;
    port_log("diag unbound frame %u: vs %08x ps %08x slot %u: words %08x %08x %08x %08x %08x; type %u format %u base %08x %ux%u tiled %u pitch %u dim %u; %s\n",
             xb_frame_number(), s_vs_container, s_ps_container, i, f0, f1, f2, f3, f5, f0 & 3u, f1 & 63u, base, (f2 & 0x1fffu) + 1u, ((f2 >> 13) & 0x1fffu) + 1u,
             f0 >> 31, ((f0 >> 22) & 0x1ffu) << 5, (f5 >> 9) & 3u, st);
}

#include "xb_d3d_tmask.h"   /* tex_slots_used: the slots a draw's shaders sample (XB_TEX_ALL=1 every one) */
static void textures_for_draw(const XbShader *vs)
{
    static u32 previous;
    static int fast = -1;
    unsigned long i;
    const XbShader *ps = xb_shader_find(s_ps_container);
    u32 used = tex_slots_used(vs);
    u32 available = (vs->vertex_texture & 1u) || (ps && ps->pixel_texture16) ? 0x1ffffu : 0xffffu;
    u32 visit = (used | previous) & available;  /* clear a disappearing slot exactly once */
    if (fast < 0) { const char *e = getenv("XB_BIND_DIRTY"); fast = !(e && *e == '0'); }
    if (!fast) visit = available;
    previous = (previous & ~available) | (used & available);
    while (_BitScanForward(&i, visit)) {
        visit &= visit - 1u;
        XbRes *r;
        XbHostTex *t = 0;
        xb_tex_gamma[i] = xb_tex_bias[i] = 0;
        xb_slot_fetch_w05[i][2] = 0;   /* set again by fetch_texture: the sampler then takes its address modes from the fetch constant */
        if (!(used >> i & 1u)) { xb_gpu_bind_texture(i, 0, s_texture[i]); continue; }   /* no shader of the draw samples it */
#ifdef XB_DEV_TEXTURE_SLOTS
        /* Guest SetTexture writes both the XPR fetch words and the header.
         * Host-created textures have no XPR data, so resolve their header first. */
        if (s_fetch_dev) s_texture[i] = rd32(s_fetch_dev + XB_DEV_TEXTURE_SLOTS + 4u * i);
#endif
        r = s_texture[i] ? find_res(s_texture[i]) : 0;
        if (!r && s_fetch_dev) t = slot_texture(i);
        else if (r && r->data) {
            t = xb_gpu_tex_plain(r->guest, r->arg[0], r->arg[1]);
            if (r->dirty) {
                texture_upload(r, t);
                r->dirty = 0;
            }
            stage_dump("tex", r->guest, 1);
        } else if (r) {
            t = host_tex(r->guest, 0);
        }
        if (t && xb_slot_fetch_w05[i][2] && xb_slot_fetch[i][3] == 2 &&
            ((xb_slot_fetch_w05[i][1] >> 9) & 3u) == 1 && !(xb_slot_fetch_w05[i][0] & 0x3fcu)) {
            /* Texture fetch word 3 bits 13..18 are signed, independent of the
             * resolve's exponent. The same texture may be read both ways. */
            int exponent = (int)(xb_slot_fetch[i][2] << 13) >> 26;
            if (exponent) t = xb_gpu_fetch_scaled(i, t, exponent);
        }
        if (!t) unbound_diag(i);
        xb_gpu_bind_texture(i, t, s_texture[i]);
    }
}

/* A vertex declaration: the elements the game described (D3DVERTEXELEMENT9, 12 bytes each on this platform: stream and offset, a
 * format word, then method, usage and usage index), kept for the host input layout made when a draw pairs it with a shader. */
typedef struct { u32 guest, n; struct { u16 stream, offset; u32 type; u8 usage, index; } el[32]; } XbDecl;

/* Mirror each aligned 64 KB xb_alloc page with 256 permanent host slots. The high 16 bits select the page
 * even when other allocations intervene. Recorded draws keep guest addresses and readers can hold slot pointers. */
#define DECL_BYTES 0x100u
#define DECL_SLOTS (0x10000u / DECL_BYTES)
static struct { XbDecl *slots; volatile LONG ready; } s_decl_pages[1u << 16];
static volatile LONG s_decl_n;

/* Called under the creator lock. Publish the page pointer and each slot through ready only after both
 * the host elements and guest header are complete. No reader needs the lock or a scan. */
static XbDecl *decl_reserve(unsigned id, u32 target)
{
    static u32 base;
    unsigned slot = id % DECL_SLOTS;
    XbDecl *d;
    if (!slot) {
        base = xb_alloc(0x10000u);
        s_decl_pages[base >> 16].slots = (XbDecl *)calloc(DECL_SLOTS, sizeof *d);
        if (!s_decl_pages[base >> 16].slots) xb_stop("d3d_resources", "cannot allocate vertex declarations", target);
    }
    d = &s_decl_pages[base >> 16].slots[slot];
    d->guest = base + slot * DECL_BYTES;
    return d;
}

static XbDecl *kit_decl_find(u32 g)
{
    unsigned page = g >> 16, slot = (g & 0xffffu) / DECL_BYTES;
    if (!g || g % DECL_BYTES || slot >= (unsigned)ReadAcquire(&s_decl_pages[page].ready)) return 0;
    return &s_decl_pages[page].slots[slot];
}

static u32 kit_get(u32 size);          /* xb_d3d_res.h: the kit's own guest memory, pooled */
static void res_drain(void);            /* xb_d3d_res.h: released resources given back once no recorded call can reach them */
static void kit_census(unsigned frame); /* xb_d3d_cb.h: XB_MEMLOG's line for the kit's Direct3D memory */
static void cb_reclaim(void);            /* xb_d3d_cb.h: command buffers the game abandoned give their lists back */

/* The header is 0x40 bytes from the kit's pool (kit_get). It was a whole xb_alloc, 64 KB for 0x40 bytes: xb_alloc's grain, not anything the header
 * needs (the library's own headers are small objects in the game's heap, word aligned; the kit's sit 0x40 apart). A slot given back is used again */
static u32 make_res(const char *kind, const TcArgs *a, u32 target)
{
    XbRes *r;
    unsigned k;
    int i;
    AcquireSRWLockExclusive(&s_res_lock);
    for (k = 0; k < s_res_n && res_slot(k)->kind; k++) {}
    if (k == s_res_n) {
        if (!(k % RES_BLOCK)) {
            unsigned page = k / RES_BLOCK;
            if (page >= sizeof s_res_blocks / sizeof *s_res_blocks)
                xb_stop("d3d_resources", "exhausted guest header space", target);
            s_res_blocks[page] = (XbRes *)calloc(RES_BLOCK, sizeof *r);
            if (!s_res_blocks[page]) xb_stop("d3d_resources", "cannot allocate resource slots", target);
            MemoryBarrier();
        }
        ++s_res_n;
    }
    r = res_slot(k);
    r->kind = kind;
    for (i = 0; i < 6; i++) r->arg[i] = (u32)a->r[i];
    r->data = r->pitch = 0, r->dirty = r->dying = 0;
    r->surface_base = ~0u;
#ifdef XB_D3D_HEADERS_2417
    if (target == 0x821cc1e8u && r->arg[4]) r->surface_base = rd32(r->arg[4]);
#endif
    MemoryBarrier();
    r->guest = kit_get(0x40);   /* last: find_res finds it once it is whole */
#ifdef XB_D3D_HEADERS_2417
    /* The shader setters add and remove a binding reference at +4.
     * The caller of CreatePixelShader / CreateVertexShader owns the first. */
    if (target == 0x821cd7b8u || target == 0x821cd9a0u) wr32(r->guest + 4, 1);
    /* 2417 GetDesc reads the surface format and dimensions directly from the guest header.
     * The device's own surfaces also need these fields for viewports sized relative to the back buffer. */
    if (target == 0x821cc1e8u || target == 0x821c9660u || target == 0x821c9620u) {
        wr32(r->guest, (rd32(r->guest) & ~0x70000u) | 0x40000u), wr32(r->guest + 0x14u, r->arg[2] & 63u), wr32(r->guest + 0x24u, 0x200u), wr32(r->guest + 0x1cu, r->arg[4] ? (rd32(r->arg[4] + 8u) & 63u) << 20 : 0u);
        wr32(r->guest + HDR_SIZE, ((r->arg[0] - 1u) & 0x1fffu) | ((r->arg[1] - 1u) & 0x1fffu) << 13);
    }
#endif
    InterlockedExchange(&s_res_hint[res_bucket(r->guest)], (LONG)k + 1);
    ReleaseSRWLockExclusive(&s_res_lock);
    D3D_LOG("d3d %s %u at %08x: args %x %x %x %x %x %x\n", kind, k, r->guest, r->arg[0], r->arg[1], r->arg[2], r->arg[3],
             r->arg[4], r->arg[5]);
    return r->guest;
}

#include "xb_rate.h"
static void read_mode(u32 pp, const char *who)
{
    s_mode.width = rd32(pp + 0);
    s_mode.height = rd32(pp + 4);
    s_mode.format = rd32(pp + 8);
    s_mode.back_buffers = rd32(pp + 12);
    s_mode.depth_format = rd32(pp + 40);
    s_mode.interval = xb_sim_interval(rd32(pp + 52));
    D3D_LOG("d3d %s %ux%u format %x, %u back buffers, depth %x, interval %u\n", who, s_mode.width, s_mode.height, s_mode.format,
             s_mode.back_buffers, s_mode.depth_format, s_mode.interval);
}

/* An entry whose only effect in the library is to write GPU state the host has no use for yet: answered with 0 and logged once with
 * the arguments, so the table of what the port does stays honest. */
static int state_only(u32 target, const TcArgs *a, u64 *r3, const char *what)
{
    static u32 seen[64];
    unsigned i;
    for (i = 0; i < sizeof seen / sizeof *seen && seen[i]; i++)
        if (seen[i] == target) goto done;
    if (i < sizeof seen / sizeof *seen) seen[i] = target;
    D3D_LOG("d3d %08x %s: args %x %x %x %x, answered 0, no effect\n", target, what, (u32)a->r[1], (u32)a->r[2], (u32)a->r[3], (u32)a->r[4]);
done:
    *r3 = 0;
    return 1;
}

#include "xb_d3d_th.h"

#include "xb_d3d_time.h"   /* XB_SAMPLE: the time of each entry and draw step */
#include "xb_d3d_vtx.h"    /* a draw's vertex layout, and its converted vertices kept */
#include "xb_d3d_vkeep.h"   /* XB_VTX_KEEP: a palette draw converts only its palette inputs when the rest is unchanged */
#include "xb_d3d_vconv.h"  /* the vertex conversion: the old loop (XB_VTX_OLD=1), the per-draw one, and the byte check (XB_VTX_CHECK=1) */
#include "xb_d3d_v2417.h"  /* the per-draw conversion of a 2417 declaration's draw */
static void draw_vertices(unsigned prim, unsigned n, u32 p, u32 stride);
#include "xb_d3d_unique.h"  /* XB_VTX_UNIQUE without a plan, XB_BEGIN_BYPASS, XB_QUAD_INDEX */
#include "xb_d3d_gpal.h"   /* XB_GPU_PAL: a skinned draw's palette inputs filled on the host GPU */
#include "xb_d3d_vpal.h"   /* XB_GPU_SKIN: a skinned draw's palettes read by its vertex shader */
#include "xb_d3d_draw_cache.h"   /* draw_layout, and XB_DRAW_CACHE: an unchanged indexed draw given its last key */
