/* D3D8's state (xbp_d3d.h): render, texture-stage and transform state kept for the draws; stream, index, texture and
 * shader bindings; the frame's end (D3DDevice_Swap: the vertical-blank callback, the picture shown, the tick's end);
 * the device's capabilities. A state the draws do not use yet is taken and dropped.
 *
 * Nearest existing: targets/gamecube_ppc/port/runtime/gc_gx_state.c (the GameCube's state, from its FIFO registers). */
#include <windows.h>
#include <string.h>
#include "xbp_d3d.h"
#include "base.h"
#include "host.h"
#include "qa_step.h"
#include "qa_export.h"
#define SIMPLE(m) g_xd.simple[((m) - 0x300u) / 4u]
extern const u32 xbp_d3d_vblank_offset;
extern const u32 xbp_d3d_tss_slot, xbp_d3d_ambient_slot;
#include "xbp_d3d_light_state.h"
#include "xbp_d3d_view.h"

/* Inline XDK setters write into guest RAM. Pull deferred state at draw boundaries. */
void xbp_d3d_tss_sync(void)
{
    sync_light_states();
    sync_transforms();
    if (!g_xd.tss_guest) return;
    const u8 *table = xbp_ram(g_xd.tss_guest, sizeof g_xd.tss);
    if (!table) return;
    for (u32 stage = 0; stage < 4u; stage++) {
        u32 states[32];
        memcpy(states, table + stage * sizeof states, sizeof states);
        if (!states[12] || states[12] > 26u) continue;
        for (u32 state = 0; state < 32u; state++) {
            if (g_xd.tss[stage][state] == states[state]) continue;
            g_xd.tss[stage][state] = states[state];
            XBP_MARK(g_xd.tss[stage][state]);
        }
    }
}

static void set_tss(u32 stage, u32 index, u32 value)
{
    g_xd.tss[stage][index] = value;
    XBP_MARK(g_xd.tss[stage][index]);
    if (g_xd.tss_guest) wr32(g_xd.tss_guest + (stage * 32u + index) * 4u, value);
}

static u32 vblank_event(void)
{
    return g_xd.device && xbp_d3d_vblank_offset ? g_xd.device + xbp_d3d_vblank_offset : 0;
}

void xbp_d3d_state_init(void)
{
    u32 event = vblank_event();
    g_xd.tss_guest = xbp_d3d_tss_slot;
    g_xd.ambient_guest = xbp_d3d_ambient_slot;
    g_xd.color_vertex = g_xd.diffuse_source = 1u;
    g_xd.ambient_source = g_xd.emissive_source = 0;
    if (event) {
        wr32(event, 0x00040000u); /* notification event, four dwords */
        wr32(event + 4u, 0);
        wr32(event + 8u, event + 8u);
        wr32(event + 12u, event + 8u);
    }
    for (u32 i = 0; i < 10u; i++) {
        memset(g_xd.xf[i], 0, sizeof g_xd.xf[i]);
        g_xd.xf[i][0] = g_xd.xf[i][5] = g_xd.xf[i][10] = g_xd.xf[i][15] = 1.0f;
    }
    init_transforms();
    for (u32 k = 0; k < 4u; k++) g_xd.material.diffuse[k] = g_xd.material.ambient[k] = 1.0f;
    g_xd.table_fog[3] = g_xd.table_fog[4] = 0x3F800000u; /* end, density */
    g_xd.fog.mode = 0x2601u;
    g_xd.fog.params[0] = 2.0f;
    SIMPLE(0x354u) = 0x203u, SIMPLE(0x33Cu) = 0x207u, SIMPLE(0x344u) = 1u, SIMPLE(0x348u) = 0;
    SIMPLE(0x35Cu) = 1u, SIMPLE(0x358u) = 0x01010101u, SIMPLE(0x350u) = 0x8006u;
    SIMPLE(0x360u) = SIMPLE(0x36Cu) = 0xFFu;
    SIMPLE(0x364u) = 0x207u;
    SIMPLE(0x380u) = 8u; /* one pixel in NV097's 1/8 pixel units */
    SIMPLE(0x370u) = SIMPLE(0x374u) = SIMPLE(0x378u) = 0x1E00u;
    g_xd.cull = 0x901u, g_xd.front = 0x900u, g_xd.zenable = 1u, g_xd.fill = 0x1B02u, g_xd.tfactor = 0xFFFFFFFFu;
    g_xd.vp[2] = (f32x)g_xd.bb_w, g_xd.vp[3] = (f32x)g_xd.bb_h, g_xd.vp[5] = 1.0f;
    g_xd.tss[0][12] = 4u, g_xd.tss[0][14] = 2u, g_xd.tss[0][15] = 1u, g_xd.tss[0][16] = 2u, g_xd.tss[0][18] = 2u;
    g_xd.tss[0][19] = 1u;
    for (u32 s = 1; s < 4u; s++) {
        g_xd.tss[s][12] = g_xd.tss[s][16] = 1u;
        g_xd.tss[s][XBP_TSS_TEXCOORD] = s;
    }
}

static int fog_method(u32 method, u32 value)
{
    u32 *state;
    f32x *parameter;
    switch (method) {
    case 0x029Cu: state = &g_xd.fog.mode; break;
    case 0x02A0u: state = &g_xd.fog.gen; break;
    case 0x02A4u: state = &g_xd.fog.enable; break;
    case 0x02A8u: state = &g_xd.fog.color; break;
    default:
        if (method >= 0x09C0u && method <= 0x09C8u)
            parameter = &g_xd.fog.params[(method - 0x09C0u) / 4u];
        else if (method >= 0x09D0u && method <= 0x09DCu)
            parameter = &g_xd.fog.plane[(method - 0x09D0u) / 4u];
        else return 0;
        memcpy(parameter, &value, sizeof value);
        XBP_MARK(*parameter);
        return 1;
    }
    *state = value;
    XBP_MARK(*state);
    return 1;
}

int xbp_d3d_simple_state(u32 method, u32 value)
{
    if (method < 0x300u || method >= 0x300u + 4u * 0x60u) return fog_method(method, value);
    if (method == 0x32Cu) {
        g_xd.stencil = value;
        XBP_MARK(g_xd.stencil);
        return 1;
    }
    SIMPLE(method) = value;
    XBP_MARK(SIMPLE(method));
    return 1;
}

/* D3DDevice_SetRenderState_Simple: fastcall, ecx the NV2A method (push-buffer encoded), edx the value */
static int h_simple(XbCpu *c, u32 *r)
{
    xbp_d3d_simple_state(c->ecx & 0x1FFCu, c->edx);
    *r = 0;
    return 1;
}

/* The non-inline setter takes an Xbox D3DRS index, not a push-buffer method. */
static int h_render_state(XbCpu *c, u32 *r)
{
    static const u16 methods[] = {
        0x354, 0x33C, 0x304, 0x300, 0x340, 0x344, 0x348, 0x35C, 0x310, 0x37C,
        0x358, 0x374, 0x378, 0x364, 0x368, 0x36C, 0x360, 0x350, 0x34C
    };
    u32 state = D3A(0), value = D3A(1);
    if (state - 57u < sizeof methods / sizeof methods[0])
        xbp_d3d_simple_state(methods[state - 57u], value);
    else if (state == 145u) xbp_d3d_simple_state(0x370u, value);
    else if (state == 149u) set_z_bias(value);
    else if (state == 157u) set_line_width(value);
    else if (state == 138u)
        fog_method(0x02A8u, (value & 0xFF00FF00u) | ((value >> 16) & 255u) | ((value & 255u) << 16));
    else {
        u32 *field;
        switch (state) {
        case 127: field = &g_xd.presentation_interval; break;
        case 139: field = &g_xd.fill; break;
        case 143: field = &g_xd.zenable; break;
        case 144: field = &g_xd.stencil; break;
        case 146: field = &g_xd.front; break;
        case 147: field = &g_xd.cull; break;
        case 148: field = &g_xd.tfactor; break;
        default: set_light_state(state, value); return *r = 0, 1;
        }
        *field = value;
        XBP_MARK(*field);
    }
    *r = 0;
    return 1;
}

typedef struct RsEnt {
    const char *name;
    u32 *field;
} RsEnt;

static int one_value(const char *name, XbCpu *c, u32 *r)
{
    static const RsEnt rs[] = {
        {"D3DDevice_SetRenderState_CullMode", &g_xd.cull}, {"D3DDevice_SetRenderState_FrontFace", &g_xd.front},
        {"D3DDevice_SetRenderState_ZEnable", &g_xd.zenable}, {"D3DDevice_SetRenderState_FillMode", &g_xd.fill},
        {"D3DDevice_SetRenderState_TextureFactor", &g_xd.tfactor}, {"D3DDevice_SetRenderState_StencilEnable", &g_xd.stencil},
        {NULL, NULL}};
    if (strncmp(name, "D3DDevice_SetRenderState_", 25) && strncmp(name, "D3DDevice_SetTextureState_", 26)) return -1;
    for (const RsEnt *e = rs; e->name; e++)
        if (!strcmp(e->name, name)) {
            *e->field = D3A(0);
            XBP_MARK(*e->field);
        }
    if (!strcmp(name, "D3DDevice_SetRenderState_StencilFail")) xbp_d3d_simple_state(0x370u, D3A(0));
    if (!strcmp(name, "D3DDevice_SetRenderState_LineWidth")) set_line_width(D3A(0));
    if (!strcmp(name, "D3DDevice_SetRenderState_ZBias")) set_z_bias(D3A(0));
    if (!strcmp(name, "D3DDevice_SetTextureState_TexCoordIndex"))
        set_tss(D3A(0) & 3u, XBP_TSS_TEXCOORD, D3A(1));
    if (!strcmp(name, "D3DDevice_SetTextureState_BumpEnv")) {
        u32 state = D3A(1);
        if (state >= 22u && state <= 27u) set_tss(D3A(0) & 3u, state, D3A(2));
    }
    if (!strcmp(name, "D3DDevice_SetRenderState_FogColor")) {
        u32 argb = D3A(0);
        fog_method(0x02A8u, (argb & 0xFF00FF00u) | ((argb >> 16) & 255u) | ((argb & 255u) << 16));
    }
    if (!strcmp(name, "D3DDevice_SetRenderState_FogEnable")) fog_method(0x02A4u, D3A(0));
    *r = 0;
    return 1;
}

static int h_tss(XbCpu *c, u32 *r)
{
    set_tss(D3A(0) & 3u, D3A(1) & 31u, D3A(2));
    return *r = 0, 1;
}

int xbp_viewport_keep; /* --xbox-rt-viewport keep */

static int h_texture(XbCpu *c, u32 *r)
{
    u32 stage = D3A(0) & 3u;
    g_xd.tex[stage] = D3A(1);
    XBP_MARK(g_xd.tex[stage]);
    return *r = 0, 1;
}
static int h_palette(XbCpu *c, u32 *r)
{
    u32 stage = D3A(0) & 3u;
    g_xd.pal[stage] = D3A(1);
    XBP_MARK(g_xd.pal[stage]);
    return *r = 0, 1;
}
static int h_stream(XbCpu *c, u32 *r)
{
    u32 stream = D3A(0) & 15u;
    g_xd.stream[stream] = D3A(1);
    g_xd.stride[stream] = D3A(2);
    XBP_MARK(g_xd.stream[stream]);
    XBP_MARK(g_xd.stride[stream]);
    return *r = 0, 1;
}
extern const u32 xbp_d3d_index_data_slot;

void xbp_d3d_sync_indices(void)
{
    if (xbp_d3d_index_data_slot)
        wr32(xbp_d3d_index_data_slot, g_xd.ib ? rd32(g_xd.ib + 4u) : 0u);
}

static int h_indices(XbCpu *c, u32 *r)
{
    g_xd.ib = D3A(0), g_xd.base_vertex = D3A(1);
    XBP_MARK(g_xd.ib);
    XBP_MARK(g_xd.base_vertex);
    xbp_d3d_sync_indices();
    *r = 0;
    return 1;
}
static int h_vshader(XbCpu *c, u32 *r)
{
    g_xd.vshader = D3A(0);
    XBP_MARK(g_xd.vshader);
    return *r = 0, 1;
}
static int h_get_vshader(XbCpu *c, u32 *r) { wr32(D3A(0), g_xd.vshader); return *r = 0, 1; }

static int h_constant_mode(XbCpu *c, u32 *r)
{
    g_xd.constant_mode = D3A(0);
    XBP_MARK(g_xd.constant_mode);
    return *r = 0, 1;
}
static int h_vbcb(XbCpu *c, u32 *r) { g_xd.vbcb = D3A(0); *r = 0; return 1; }

/* D3DDevice_SetRenderTarget(pRenderTarget, pNewZStencil): NULL keeps that one */
static int h_render_target(XbCpu *c, u32 *r)
{
    if (D3A(0)) {
        g_xd.rt = D3A(0);
        if (!xbp_viewport_keep) viewport_whole_target();
    }
    g_xd.zs = D3A(1);
    *r = 0;
    return 1;
}

/* Vertical blanks at 60 Hz of the real clock (or one per call on the fixed clock): each one passed is told to the title's
 * callback (D3DVBLANKDATA: VBlank, Swap, Flags); wait: block until the next one, as BlockUntilVerticalBlank does */
static u64 s_vb_next;
static u32 s_vblanks;
u32 xbp_pace_div = 1u; /* xbp_rate.h: 2 while a 60 tick title runs at 120: blanks at 120 Hz */
static void vblank_one(XbCpu *c)
{
    u32 event = vblank_event();
    if (event) wr32(event + 4u, 1);
    s_vblanks++;
#ifndef XBP_GPU_REPLAY
    if (qa_export_on) qa_export_vblank();
#endif
    qa_step_vblank(); /* --step-ipc: a step ends after its blanks even while nothing is presented (a load) */
    if (!g_xd.vbcb) return;
    if (!g_xd.vbdata) g_xd.vbdata = xbp_d3d_object(16u);
    wr32(g_xd.vbdata, s_vblanks), wr32(g_xd.vbdata + 4u, g_xd.frames), wr32(g_xd.vbdata + 8u, 0);
    xbp_guest_call(c, g_xd.vbcb, 1, &g_xd.vbdata);
}

static void vblanks(XbCpu *c, int wait, u64 deadline)
{
    u64 now = xbp_now_ms() * 3u, step = 50u / xbp_pace_div; /* thirds of a millisecond: 60 Hz is 50 */
    if (host_fixed_clock() && !xbp_deterministic_clock) {
        if (wait) vblank_one(c);
        return;
    }
    if (!s_vb_next) s_vb_next = now + step;
    if (wait && now < s_vb_next) { /* the console's wait for its display: the other threads run meanwhile */
        u64 next = (s_vb_next + 2u) / 3u;
        xbp_thread_yield(XBP_Y_DELAY, deadline && deadline < next ? deadline : next, 0);
        now = xbp_now_ms() * 3u;
    }
    for (u32 n = 0; now >= s_vb_next && n < 8u; n++) {
        s_vb_next += step;
        vblank_one(c);
    }
    if (now >= s_vb_next) s_vb_next = now + step; /* far behind (a load): no burst of callbacks */
}

void xbp_interrupts(XbCpu *c, u32 esp)
{
    u32 saved = c->esp;
    if (!g_xd.device || (host_fixed_clock() && !xbp_deterministic_clock)) return;
    c->esp = esp; /* the callback runs below the interrupted code's live stack */
    vblanks(c, 0, 0);
    c->esp = saved;
}

int xbp_d3d_wait_vblank(XbCpu *c, u32 body, u64 deadline)
{
    if (!body || body != vblank_event()) return 0;
    vblanks(c, 1, deadline);
    return 1;
}

static int h_vblank_wait(XbCpu *c, u32 *r) { vblanks(c, 1, 0); *r = 0; return 1; }

/* D3DDevice_Swap(Flags): the frame ends when D3D's own Swap shows one. Flags 0 is COPY | FINISH. A device that copies
 * its back buffer to the front (multisampled, or the copy swap effect) shows it on COPY or BYPASSCOPY and only
 * finishes on FINISH; any other device shows it on FINISH. Deathrow draws a white veil between Swap(BYPASSCOPY) and
 * Swap(FINISH) that its multisampled device never shows; showing both made every other frame white. */
int xbp_d3d_copy_swap;
static int h_swap(XbCpu *c, u32 *r)
{
    u32 flags = D3A(0) ? D3A(0) : 5u;
    if (!(flags & (xbp_d3d_copy_swap ? 3u : 4u))) {
        *r = g_xd.frames;
        return 1;
    }
    g_xd.frames++;
    vblanks(c, 0, 0);
    xbp_gpu_present();
    xbp_shot_frame(g_xd.frames);
    if (g_xd.frames <= 3u || g_xd.frames % 600u == 0) port_log("d3d frame %u: %u draws so far\n", g_xd.frames, g_xd.draws);
    xbp_tick_end();
    *r = g_xd.frames;
    return 1;
}

static int h_ok(XbCpu *c, u32 *r) { (void)c; *r = 0; return 1; }

static int h_reset(XbCpu *c, u32 *r)
{
    u32 pp = D3A(0);
    g_xd.presentation_interval = pp ? rd32(pp + 48u) : 0;
    return h_ok(c, r);
}

const XbpD3dEntry xbp_state_entries[] = {
    {"D3DDevice_SetRenderState_Simple", h_simple}, {"D3DDevice_SetTextureStageStateNotInline", h_tss},
    {"D3DDevice_SetTextureStageState", h_tss},
    {"D3DDevice_SetRenderStateNotInline", h_render_state}, {"D3DDevice_SetTransform", h_set_transform},
    {"D3DDevice_GetTransform", h_get_transform}, {"D3DDevice_SetViewport", h_viewport}, {"D3DDevice_GetViewport", h_get_viewport},
    {"D3DDevice_GetViewportOffsetAndScale", h_vp_offset_scale}, {"D3DDevice_SetTexture", h_texture},
    {"D3DDevice_SetPalette", h_palette}, {"D3DDevice_SetStreamSource", h_stream}, {"D3DDevice_SetIndices", h_indices},
    {"D3DDevice_SetVertexShader", h_vshader}, {"D3DDevice_GetVertexShader", h_get_vshader},
    {"D3DDevice_SetVerticalBlankCallback", h_vbcb}, {"D3DDevice_SetRenderTarget", h_render_target},
    {"D3DDevice_Swap", h_swap}, {"D3DDevice_BlockUntilVerticalBlank", h_vblank_wait}, {"D3DDevice_GetDeviceCaps", h_caps},
    {"D3DDevice_SetScissors", h_set_scissors}, {"D3DDevice_Reset", h_reset},
    {"D3DDevice_SetMaterial", h_material}, {"D3DDevice_SetLight", h_light}, {"D3DDevice_LightEnable", h_light_enable},
    {"D3DDevice_SetGammaRamp", h_ok}, {"D3DDevice_SetFlickerFilter", h_ok}, {"D3DDevice_SetSoftDisplayFilter", h_ok},
    {"D3DDevice_SetScreenSpaceOffset", h_ok}, {"D3DDevice_SetShaderConstantMode", h_constant_mode},
    {NULL, NULL}};

int xbp_d3d_state_call(const char *name, XbCpu *c, u32 *ret)
{
    int done;
    for (const XbpD3dEntry *e = xbp_state_entries; e->name; e++)
        if (!strcmp(e->name, name)) return e->h(c, ret);
    if ((done = one_value(name, c, ret)) >= 0) return done;
    return xbp_d3d_draw_call(name, c, ret);
}

#ifndef XBP_GPU_REPLAY
#include "xbp_rewind_internal.h"
void rw_state(RwState *s)
{
    RW(s_vb_next); RW(s_vblanks);
}
#endif
