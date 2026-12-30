/* The kit's Direct3D 8 (XDK 4721) on the base's Direct3D 11: the cut D3D8 functions (xbp_hle.c) are answered here by
 * their XDK names. Resources are the title's own structs in guest memory (D3DResource: Common, Data, Lock; a pixel
 * container adds Format and Size; a surface adds Parent), read where they are used, because titles build vertex
 * buffers and textures themselves (XGSetTextureHeader, D3DResource_Register) as often as through D3D. State is kept
 * here. Both vertex paths feed the same host rasterizer, pixel shaders and render targets (xbp_d3d_gpu.c). */
#ifndef XBP_D3D_H
#define XBP_D3D_H
#include "xbp.h"

#ifndef XBP_GPU_REPLAY
#include "play_stats.h"
#define XBP_DRAW_TIME(enter) play_stats_draw(enter)
#else
#define XBP_DRAW_TIME(enter) ((void)0)
#endif
typedef struct XbpArgs {
    const XbCpu *cpu;
    u32 esp, word[8];
} XbpArgs;
extern XbpArgs xbp_args[64];
extern u32 xbp_thread_slot;
#if defined(XBP_PORT) && !defined(XBP_GPU_REPLAY)
static __forceinline const u32 *xbp_arg_words(const XbCpu *cpu)
{
    const XbpArgs *a = xbp_args + xbp_thread_slot;
    return a->cpu == cpu && a->esp == cpu->esp ? a->word : NULL;
}
static __forceinline u32 xbp_d3_arg(const XbCpu *cpu, u32 index)
{
    const u32 *args = xbp_arg_words(cpu);
    return args && index < 8 ? args[index] : rd32(cpu->esp + 4u + 4u * index);
}
#define D3A(i) xbp_d3_arg(c, (u32)(i))
#else
#define D3A(i) rd32(c->esp + 4u + 4u * (u32)(i))
#endif
#include "xbp_d3d_ops.h"
typedef float f32x;
typedef int (*XbpD3dHandler)(XbCpu *c, u32 *ret);
typedef struct XbpD3dEntry {
    const char *name;
    XbpD3dHandler h;
} XbpD3dEntry;
extern const XbpD3dEntry xbp_state_entries[], xbp_draw_entries[], xbp_vsh_entries[];

enum { XBP_TSS_TEXCOORD = 28 };

/* D3DCOMMON_TYPE_* (Common bits 16..18) */
enum { XR_VB = 0, XR_IB = 1, XR_PUSH = 2, XR_PAL = 3, XR_TEX = 4, XR_SURF = 5 };

typedef struct XbpTexInfo { /* a pixel container's shape, from its Format and Size words */
    u32 data, fmt, w, h, pitch, levels, swizzled, cube, bpp, dxt; /* data: physical; bpp in bits; dxt: 0, 1, 3 or 5 */
} XbpTexInfo;
typedef struct XbpTexHead { /* one bind's reading of a header: its Format and Size words and what they decode to */
    u32 res, format, size;
    int ok; /* xbp_tex_info's answer */
    XbpTexInfo t;
} XbpTexHead;

/* D3DMATERIAL8 and D3DLIGHT8, in SDK field order. */
typedef struct XbpMaterial {
    f32x diffuse[4], ambient[4], specular[4], emissive[4], power;
} XbpMaterial;
typedef struct XbpLight {
    u32 type;
    f32x diffuse[4], specular[4], ambient[4], position[3], direction[3];
    f32x range, falloff, attenuation[3], theta, phi;
} XbpLight;

typedef struct XbpD3d {
    u32 d3d, device, backbuffer, depth, rt, zs, bb_w, bb_h;
    u32 tex[4], pal[4], stream[16], stride[16], ib, base_vertex, vshader;
    f32x xf[10][16];  /* D3DTS_VIEW 0, PROJECTION 1, TEXTURE0..3 2..5, WORLD 6..9 */
    f32x vp[6];       /* X Y Width Height MinZ MaxZ */
    u32 simple[0x60]; /* the simple render states by NV2A method, (method - 0x300) / 4 */
    u32 cull, front, zenable, fill, tfactor, stencil, vbcb, vbdata;
    u32 tss[4][32];   /* texture stage states by the XDK's D3DTSS numbering */
    u32 draws, skipped_vs, skipped_rt, skipped_fmt, frames, clears;
    u32 pshader, constant_mode;
    struct {
        u32 mode, gen, enable, color;
        f32x params[3], plane[4];
    } fog;
    u32 tss_guest;
    u32 ps_const[8], ps_written;
    XbpMaterial material;
    XbpLight lights[8];
    u32 lights_on, ambient_guest, ambient;
    /* Guest light indices are independent of the eight active hardware slots.
     * Keep the old capture prefix intact. Unset lighting preserves legacy packs. */
    u32 lighting, lights_high;
    XbpLight more_lights[56];
    /* SwitchTexture writes NV097 registers directly, without a guest object. */
    struct { u32 data, format, size; } switched[4];
    /* Appended so older GPU packs retain their device-state prefix. */
    u32 color_vertex, diffuse_source, ambient_source, emissive_source;
    u32 presentation_interval;
    u32 table_fog[6]; /* D3DRS_FOGENABLE through D3DRS_RANGEFOGENABLE */
    u32 scissor_count, scissor_exclusive; /* D3DDevice_SetScissors: Count 0 is off; Exclusive draws outside */
    s32 scissor_rects[8][4];              /* D3DRECT x1 y1 x2 y2, render target pixels */
    struct { u32 size, min_size, sprite, scale, a, b, c, max_size; } point;
} XbpD3d;
extern XbpD3d g_xd;
/* Private texture IDs outside guest RAM. Never pass these to rd32. */
#define XBP_SWITCH_BASE 0xFFF00000u
static inline int xbp_switched(u32 res) { return res - XBP_SWITCH_BASE < 4u; }
static inline u32 xbp_texture_format(u32 res)
{
    return xbp_switched(res) ? g_xd.switched[res - XBP_SWITCH_BASE].format : rd32(res + 12u);
}
static inline u32 xbp_texture_size(u32 res)
{
    return xbp_switched(res) ? g_xd.switched[res - XBP_SWITCH_BASE].size : rd32(res + 16u);
}
static inline XbpLight *xbp_light(u32 i) { return i < 8u ? &g_xd.lights[i] : &g_xd.more_lights[i - 8u]; }
void xbp_fixed_uv(f32x *uv, u32 stage, const f32x *pos, const u8 *normal);
f32x xbp_point_size(const f32x *pos, const void *attribute);
void xbp_fixed_prepare(void); /* once per draw, before xbp_fixed_uv, xbp_fvf_color or the fixed declaration path */
u32 xbp_fvf_color(const f32x *pos, const u8 *normal, const u8 *diffuse, const u8 *specular);
void xbp_restore_light_states(const u8 *mask);

/* Xbox D3DPIXELSHADERDEF and the guest D3D pixel shader object's layout. */
#define XBP_PS_DEF_WORDS 60u
#define XBP_PS_DEF_PTR 8u
const u32 *xbp_ps_definition(u32 handle);
int xbp_ps_premultiplied(u32 handle);
u32 xbp_ps_composite_stage(u32 handle);
/* xbp_d3d.c */
int xbp_d3d_role(const XbpFn *f, XbCpu *c, u32 *ret);
void xbp_d3d_report(void);
typedef enum XbpVertexPath {
    VP_PROGRAM, VP_FIXED, VP_FVF, VP_PUSH, VP_UNAVAILABLE, VP_DIAGNOSTICS,
    VP_UNSUPPORTED, VP_POINT_SCALE, VP_SPOT, VP_INDICES, VP_DECL_LIMIT, VP_FAILED,
    VP_PENDING, VP_UI, VP_SPAN, VP_UPLOAD, VP_FVF_GPU, VP_FVF_RHW, VP_COUNT
} XbpVertexPath;
extern XbpVertexPath g_xbp_vertex_path;
void xbp_gv_report(void);
u32 xbp_d3d_object(u32 size);
/* xbp_d3d_res.c */
extern const XbpD3dEntry xbp_res_entries[];
u32 xbp_cube_stride(const XbpTexInfo *t);
u32 xbp_level_offset(const XbpTexInfo *t, u32 level);
u32 xbp_res_type(u32 res);
int xbp_tex_info(u32 res, XbpTexInfo *t);
int xbp_tex_head(u32 res, XbpTexHead *h); /* read afresh from guest memory at every call: h lives for one draw only */
static inline void xbp_target_size(u32 *w, u32 *h)
{
    XbpTexInfo info;
    *w = g_xd.bb_w ? g_xd.bb_w : 640u;
    *h = g_xd.bb_h ? g_xd.bb_h : 480u;
    if (g_xd.rt != g_xd.backbuffer && xbp_tex_info(g_xd.rt, &info)) *w = info.w, *h = info.h;
}
u32 xbp_surface_new(u32 w, u32 h, u32 fmt);
/* xbp_d3d_state.c */
/* --xbox-rt-viewport keep: SetRenderTarget leaves the viewport alone (the kit before 2026-12-15); the default resets it to
 * the new target as the XDK does */
extern int xbp_viewport_keep;
int xbp_d3d_state_call(XbpOp op, XbCpu *c, u32 *ret);
void xbp_d3d_state_init(void);
void xbp_d3d_tss_sync(void);
void xbp_restore_transforms(void);
f32x xbp_fog_coordinate(const f32x *pos, f32x spec_alpha, f32x fog_coord);
int xbp_d3d_simple_state(u32 method, u32 value);
int xbp_query_call(XbpOp op, XbCpu *c, u32 *ret);
int xbp_query_method(u32 method, u32 value);
void xbp_query_poll(void);
void xbp_query_draw(double samples_per_pixel);
int xbp_query_counting(void);       /* 1 between a visibility test's Begin and End */
int xbp_block_call(XbpOp op, XbCpu *c, u32 *ret);
void xbp_block_sync_recording(void);
void xbp_block_mark(const void *field, size_t size);
void xbp_block_mark_constant(u32 at);
void xbp_d3d_sync_indices(void);
#define XBP_MARK(field) xbp_block_mark(&(field), sizeof(field))
/* xbp_d3d_push.c: guest CDevice command ring */
void xbp_push_init(void);
void xbp_push_flush(void);
int xbp_push_call(XbpOp op, XbCpu *c, u32 *ret);
void xbp_push_report(void);
int xbp_push_vertex_method(u32 method, u32 value);
/* xbp_d3d_draw.c: the draw calls, vertices turned into host vertices (clip space, texture 0, colour) */
struct XbpHv;
extern int g_wide_check; /* base/wide_check.c: --wide-check */
void xbp_wide_check(const struct XbpHv *v, u32 n, float edge); /* xbp_wide_check.c: the cull data's boxes */
typedef struct XbpHv {
    f32x p[4], uv[2];
    u32 c; /* D3DCOLOR, ARGB */
    f32x uv_extra[3][2], fog;
    u32 specular; /* D3DCOLOR, ARGB */
    f32x tex_z[4], tex_q[4], point_size;
} XbpHv;
#ifdef XBP_GPU_REPLAY
#define xbp_pace_fvf(src, stride, hv, n) ((void)0)
#else /* xbp_pace_kit.h: a fixed-function draw's positions (three floats first) for the pace check's camera fit */
void xbp_pace_fvf(const u8 *src, u32 stride, const XbpHv *hv, u32 n);
#endif
enum { XG_POINTS, XG_LINES, XG_TRIS };
/* hi is exclusive, including incomplete primitive tails. at is a verified raw-ring offset or ~0u. */
typedef struct XbpIndices {
    const u16 *data;
    u32 prim, count, lo, hi, at;
} XbpIndices;
XbpIndices xbp_index_bounds(u32 prim, const u16 *data, u32 count);
/* Optional synchronous vertex producer. Stream pointers live until submit
 * returns. Capture, tracing and projection adjustment use materialized data. */
typedef struct XbpVshBatch {
    const struct XbpVsh *shader;
    const u8 *const *base;
    const u32 *stride;
    const u16 *indices;
    int viewport;
} XbpVshBatch;
void xbp_vsh_fill(const XbpVshBatch *job, XbpHv *dst, u32 vertices);
int xbp_d3d_draw_call(const char *name, XbCpu *c, u32 *ret);
/* xbp_d3d_gpu.c */
int xbp_gpu_init(u32 bb_w, u32 bb_h);
void xbp_gpu_clear(u32 flags, u32 argb, f32x z, u32 stencil);
void xbp_gpu_draw(const XbpIndices *ix, const XbpHv *v, u32 nv, int pretransformed, const XbpVshBatch *job);
void xbp_d3d_submit(u32 prim, const XbpHv *hv, u32 nv, const u16 *idx, u32 count, int pre, const XbpVshBatch *job);
void xbp_d3d_wvp(f32x *o);                                                         /* World x View x Projection */
int xbp_d3d_vsh_call(const char *name, XbCpu *c, u32 *ret);                        /* xbp_d3d_vsh.c */
int xbp_vsh_known(u32 handle);
void xbp_vsh_draw(XbpIndices ix, u32 first, const u8 *up, u32 up_stride);
void xbp_gpu_present(void);
/* xbp_d3d_scissor.c: the guest's scissors as host bands; the draw (ctx: ID3D11DeviceContext*) once per band */
u32 xbp_scissor_bands(s32 out[][4], u32 cap, u32 w, u32 h);
void xbp_scissor_draw(void *ctx, u32 indices, u32 first, float sx, float sy);
/* xbp_d3d_passes.c: --dump-passes F (phangrade.gpu_passes.v1); rtv: the target's ID3D11RenderTargetView* */
extern int g_xbp_passes_on;
int xbp_passes_option(const char *arg, const char *value);
void xbp_passes_clear(void *rtv, u32 flags, u32 argb);
void xbp_passes_copy(u32 source, u32 dest);
void xbp_passes_draw(void *rtv, int topo, const XbpHv *v, u32 nv, u32 ni, int pre);
void xbp_passes_present(void);
u32 xbp_passes_index(void);                       /* the open pass's pass_index, ~0u when none */
u8 *xbp_passes_read(void *rtv, u32 *w, u32 *h);   /* a target's pixels as RGBA (malloc), NULL if not 8-bit RGBA */
/* xbp_d3d_chan.c: --qa-channel-dump P[,P...] --qa-channel-dir DIR redraws listed passes on black in 7 shader taps */
extern int g_xbp_chan_on;
const char *xbp_chan_source(int program);         /* xbp_d3d_pipeline.h: the channel build of a draw shader */
#ifdef XBP_GPU_REPLAY
static inline int xbp_chan_option(const char *arg, const char *value) { (void)arg, (void)value; return 0; }
static inline void xbp_chan_draw(int program, u32 indices, u32 first, float sx, float sy)
{
    (void)program, (void)indices, (void)first, (void)sx, (void)sy;
}
static inline void xbp_chan_flush(void) {}
#else
int xbp_chan_option(const char *arg, const char *value);
void xbp_chan_draw(int program, u32 indices, u32 first, float sx, float sy);
void xbp_chan_flush(void);
#endif
/* xbp_d3d_pick.c: the Scrubber's draw-id pass (base scrub_pick.h). One draw, its state bound:
 * on_full: into a full-size, single-sampled target; back: that is the back buffer. composite: it samples a full-size
 * target. scene, fitted, wide: how the wide view treats it. heads[i], srv[i] (srv[4 + i] for a cube map): stage i's
 * texture, set only where the textures bit i (4 + i) is. sx, sy: host target pixels per guest pixel. */
typedef struct XbpPickArgs {
    int on_full, back, composite, scene, fitted, wide, gpu, program, topo;
    u32 nv, ni, first, textures;
    float sx, sy;
    const XbpTexHead *heads;
    void *const *srv;
} XbpPickArgs;
const char *xbp_pick_source(int program);         /* xbp_d3d_pipeline.h: the PICK build of a draw shader */
#ifdef XBP_GPU_REPLAY
static inline void xbp_pick_draw(const XbpPickArgs *a) { (void)a; }
static inline void xbp_pick_present(const u32 r[4]) { (void)r; }
#else
void xbp_pick_draw(const XbpPickArgs *a);
void xbp_pick_present(const u32 r[4]);
#endif
int xbp_gpu_copy_rects(u32 source, u32 rects, u32 count, u32 dest, u32 points);
/* xbp_d3d_overlay.c */
int xbp_overlay_call(XbpOp op, XbCpu *c, u32 *ret);
void *xbp_overlay_view(u32 box[4], u32 src[4]); /* the shown overlay surface (an SRV), or NULL */
extern int xbp_d3d_copy_swap; /* Swap shows a frame on COPY or BYPASSCOPY, not FINISH */
void xbp_overlay_report(void);
int xbp_gpu_ready(void);
void xbp_gv_forget(void); /* device reset or restore: discard draw bindings and uploaded spans */
/* xbp_d3d_tex.c */
void *xbp_tex_srv(u32 res, u32 stage); /* ID3D11ShaderResourceView* of a texture, made or found; NULL if not drawable */
void *xbp_tex_view(const XbpTexHead *h, u32 stage); /* the same for a header the caller has just read */
u64 xbp_tex_key(const XbpTexHead *h, u32 stage, const void *srv, int *replaced); /* the hash xbp_tex_hook is given; 0: no bytes */
void xbp_tex_new_frame(void);
/* xbp_d3d_shot.c */
int xbp_shot_option(const char *list);
int xbp_shot_listed(void);          /* 1 with --shot-frames: its frames are drawn */
void xbp_shot_frame(u32 frame);

/* xbp_d3d_vsh.c's programs and constants (the GPU pack writes them, xbp_gpu_replay.c restores them) */
#define VSH_MAX 512u
#define INSN_MAX 136u
#define XBP_VSH_HANDLE0 0x00010001u /* the first program's handle; then every second odd number */
typedef struct XbpVshIn {
    u32 used, stream, offset, type;
} XbpVshIn;
typedef struct XbpVsh {
    u32 n, std, code[INSN_MAX][4];
    XbpVshIn in[16];
} XbpVsh;
u32 xbp_vsh_type_bytes(u32 type);
void xbp_vsh_fetch(u32 type, const u8 *data, f32x *result);
/* --xbox-gpu-vertex: an FVF draw as the fixed-function declaration d (xbp_d3d_draw_gv.h); ref: the CPU path's vertex,
 * for the XBP_GV_CHECK measurement. 1 when the GPU drew it; 0: the CPU path, g_xbp_vertex_path says why */
int xbp_gv_fvf(const XbpVsh *d, XbpIndices ix, const u8 *src, u32 stride,
               void (*ref)(const u8 *v, XbpHv *o));
void xbp_vsh_push_vertex(const XbpVsh *program, f32x v[16][4], const f32x *matrix, int composite, XbpHv *out);
extern XbpVsh *g_xbp_vsh[VSH_MAX];
extern u32 g_xbp_nvsh;
extern f32x g_xbp_vc[192][4];
/* xbp_d3d_fcap.c: the frame's records for the base's frame capture (frame_capture.h), while g_fcap_on */
extern u32 g_xbp_max_draw; /* xbp_gpu_replay --max-draw: draws past this many are skipped; ~0u for none */
int xbp_d3d_call(const char *name, XbCpu *c, u32 *ret); /* xbp_d3d.c: a D3D8 function by name (the replay's way in) */
void xbp_fcap_call(const char *name, int modelled);
void xbp_fcap_skip(const char *why, int expected);
void xbp_fcap_clear(u32 flags, u32 argb, f32x z, u32 stencil);
int xbp_fcap_draw(int topo, const XbpHv *v, u32 nv, u32 ni, int pre, const void *srv); /* 0: cut by --max-draw */
int xbp_fcap_present(void); /* the back buffer as pass_000.png, its copy and present records, final.png */
u32 xbp_tex_bytes(const XbpTexInfo *t); /* all uploaded levels, including cube face padding */
int xbp_sha256(const void *p, size_t n, char hex[65]);
#ifdef XBP_GPU_REPLAY
#define xbp_legacy_video() 0
#else
int xbp_legacy_video(void);
#endif
int xbp_gpu_front(u32 surface);
int xbp_display_surface(u32 surface);
void xbp_gpu_readback(u32 surface, u32 address, u32 pitch);
void *xbp_gpu_target(void); /* xbp_d3d_gpu.c: the back buffer's ID3D11Texture2D */
float xbp_d3d_scene_widen(void); /* Hor+ factor for full-screen scenes, 1 when off */
float xbp_d3d_view_ratio(void); /* the frame's shape over the title's 4:3 picture: above 1 wider, below 1 taller, 1 when Hor+ is off */
int xbp_d3d_drawn_view(float view[6]); /* the last draw's: x, y, width, height, and the size of the picture they are in; 0: it went elsewhere */
void xbp_d3d_title_view(int on); /* native title code: its draws are for the whole frame until this is 0 again */
/* xbp_d3d_pack.c: XBP_WRITE_GPUPACK=DIR (XBP_GPUPACK_FRAME=N, default 60) writes frame N as a gpu_pack_v1 */
extern int g_xbp_pack_on, g_xbp_pack_armed;
extern char g_xbp_pack_game[64];
void xbp_pack_init(void);
void xbp_pack_begin(u32 frame, int with_state);
void xbp_pack_call(const char *name, const XbCpu *c);
void xbp_pack_swap(u32 frames); /* at each Swap: ends the pack being written, or starts the wanted one */
/* xbp_qa_snapshot.c: --qa-emit-snapshot VB:PATH (--qa-snapshot-frames K) writes a QASNAP01 Xbox GPU pack; the call
 * hook runs before each D3D8 call is answered */
#ifdef XBP_GPU_REPLAY
static inline int xbp_qasnap_option(const char *key, const char *value) { (void)key, (void)value; return 0; }
static inline void xbp_qasnap_push(void) {}
static inline void xbp_qasnap_call(const char *name, XbCpu *c) { (void)name, (void)c; }
#else
int xbp_qasnap_option(const char *key, const char *value);
void xbp_qasnap_push(void);
void xbp_qasnap_call(const char *name, XbCpu *c);
#endif

#endif
