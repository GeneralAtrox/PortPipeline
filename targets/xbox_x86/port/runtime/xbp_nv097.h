/* The QA snapshot's NV097 (Kelvin) methods, numbered as xemu's hw/xbox/nv2a/nv2a_regs.h, and its internal interface:
 * xbp_qa_snapshot.c records, xbp_nv2a_emit.c, xbp_nv2a_combiner.c and xbp_nv2a_xform.c lower D3D8 state onto methods.
 * Matrices go out as NV2A constant rows: row i is the D3D (row-vector) matrix's column i.
 * Nearest existing: xbp_d3d.h keeps the same state as D3D8 sees it. */
#ifndef XBP_NV097_H
#define XBP_NV097_H
#include "xbp_d3d.h"
#include "qa_snapshot_xbox.h"

enum {
    NV_SURFACE_CLIP_H = 0x0200, NV_SURFACE_CLIP_V = 0x0204, NV_SURFACE_FORMAT = 0x0208, NV_SURFACE_PITCH = 0x020C,
    NV_SURFACE_COLOR_OFFSET = 0x0210, NV_SURFACE_ZETA_OFFSET = 0x0214, NV_COMBINER_ALPHA_ICW = 0x0260,
    NV_SPECULAR_FOG_CW0 = 0x0288, NV_SPECULAR_FOG_CW1 = 0x028C, NV_CONTROL0 = 0x0290, NV_LIGHT_CONTROL = 0x0294,
    NV_COLOR_MATERIAL = 0x0298, NV_FOG_MODE = 0x029C, NV_FOG_GEN_MODE = 0x02A0, NV_FOG_ENABLE = 0x02A4,
    NV_FOG_COLOR = 0x02A8, NV_WINDOW_CLIP_TYPE = 0x02B4, NV_WINDOW_CLIP_H = 0x02C0, NV_WINDOW_CLIP_V = 0x02E0,
    NV_CULL_FACE_ENABLE = 0x0308, NV_DEPTH_TEST_ENABLE = 0x030C, NV_LIGHTING_ENABLE = 0x0314,
    NV_POINT_PARAMS_ENABLE = 0x0318, NV_POINT_SMOOTH_ENABLE = 0x031C, NV_SKIN_MODE = 0x0328,
    NV_STENCIL_TEST_ENABLE = 0x032C, NV_DEPTH_MASK = 0x035C, NV_FRONT_POLYGON_MODE = 0x038C,
    NV_BACK_POLYGON_MODE = 0x0390, NV_CLIP_MIN = 0x0394, NV_CLIP_MAX = 0x0398, NV_CULL_FACE = 0x039C,
    NV_FRONT_FACE = 0x03A0, NV_MATERIAL_EMISSION = 0x03A8, NV_MATERIAL_ALPHA = 0x03B4, NV_SPECULAR_ENABLE = 0x03B8,
    NV_LIGHT_ENABLE_MASK = 0x03BC, NV_TEXGEN_S = 0x03C0, NV_TEXTURE_MATRIX_ENABLE = 0x0420, NV_POINT_SIZE = 0x043C,
    NV_PROJECTION_MATRIX = 0x0440, NV_MODEL_VIEW_MATRIX = 0x0480, NV_INVERSE_MODEL_VIEW_MATRIX = 0x0580,
    NV_COMPOSITE_MATRIX = 0x0680, NV_TEXTURE_MATRIX = 0x06C0, NV_FOG_PARAMS = 0x09C0, NV_FOG_PLANE = 0x09D0,
    NV_SCENE_AMBIENT_COLOR = 0x0A10, NV_VIEWPORT_OFFSET = 0x0A20, NV_POINT_PARAMS = 0x0A30,
    NV_COMBINER_FACTOR0 = 0x0A60, NV_COMBINER_FACTOR1 = 0x0A80, NV_COMBINER_ALPHA_OCW = 0x0AA0,
    NV_COMBINER_COLOR_ICW = 0x0AC0, NV_VIEWPORT_SCALE = 0x0AF0, NV_TRANSFORM_PROGRAM = 0x0B00,
    NV_TRANSFORM_CONSTANT = 0x0B80, NV_LIGHT_AMBIENT = 0x1000, NV_LIGHT_DIFFUSE = 0x100C, NV_LIGHT_SPECULAR = 0x1018,
    NV_LIGHT_LOCAL_RANGE = 0x1024, NV_LIGHT_INFINITE_HALF = 0x1028, NV_LIGHT_INFINITE_DIRECTION = 0x1034,
    NV_LIGHT_LOCAL_POSITION = 0x105C, NV_LIGHT_LOCAL_ATTENUATION = 0x1068, NV_VERTEX_ARRAY_OFFSET = 0x1720,
    NV_VERTEX_ARRAY_FORMAT = 0x1760, NV_SHADER_CLIP_PLANE_MODE = 0x17F8, NV_BEGIN_END = 0x17FC,
    NV_ARRAY_ELEMENT32 = 0x1808, NV_DRAW_ARRAYS = 0x1810, NV_TEXTURE_OFFSET = 0x1B00, NV_TEXTURE_FORMAT = 0x1B04,
    NV_TEXTURE_ADDRESS = 0x1B08, NV_TEXTURE_CONTROL0 = 0x1B0C, NV_TEXTURE_CONTROL1 = 0x1B10,
    NV_TEXTURE_FILTER = 0x1B14, NV_TEXTURE_IMAGE_RECT = 0x1B1C, NV_TEXTURE_PALETTE = 0x1B20,
    NV_TEXTURE_BORDER_COLOR = 0x1B24, NV_TEXTURE_BUMP_MAT = 0x1B28, NV_TEXTURE_BUMP_SCALE = 0x1B38,
    NV_TEXTURE_BUMP_OFFSET = 0x1B3C, NV_ZSTENCIL_CLEAR_VALUE = 0x1D8C, NV_COLOR_CLEAR_VALUE = 0x1D90,
    NV_CLEAR_SURFACE = 0x1D94, NV_CLEAR_RECT_H = 0x1D98, NV_CLEAR_RECT_V = 0x1D9C, NV_SPECULAR_FOG_FACTOR = 0x1E20,
    NV_COMBINER_COLOR_OCW = 0x1E40, NV_COMBINER_CONTROL = 0x1E60, NV_SHADER_STAGE_PROGRAM = 0x1E70,
    NV_DOT_RGBMAPPING = 0x1E74, NV_SHADER_OTHER_STAGE_INPUT = 0x1E78, NV_TRANSFORM_EXECUTION_MODE = 0x1E94,
    NV_TRANSFORM_PROGRAM_CXT_WRITE_EN = 0x1E98, NV_TRANSFORM_PROGRAM_LOAD = 0x1E9C,
    NV_TRANSFORM_PROGRAM_START = 0x1EA0, NV_TRANSFORM_CONSTANT_LOAD = 0x1EA4
};
#define NV_TEX(method, stage) ((u32)(method) + 0x40u * (u32)(stage))
#define NV_LIGHT(method, light) ((u32)(method) + 0x80u * (u32)(light))

/* One draw's attributes: fmt is NV097_SET_VERTEX_DATA_ARRAY_FORMAT's type | size << 4 (0x02: off); stream ~0u: off */
typedef struct XbqVertex {
    u32 fmt[16], stream[16], offset[16], stride[16];
} XbqVertex;
typedef struct XbqSkips {
    u32 immediate, push, copy, program, layout; /* calls the snapshot does not lower, by kind */
} XbqSkips;
extern QaXboxGpu0 g_xbq_gpu;
extern XbqSkips g_xbq_skip;

/* xbp_qa_snapshot.c: records. xbq_state skips a value the replay already holds. */
void xbq_method(u32 method, u32 value);
void xbq_state(u32 method, u32 value);
void xbq_statef(u32 method, f32x value);
void xbq_states(u32 method, const u32 *values, u32 n);
void xbq_ram(u32 phys, u32 bytes);    /* UMA bytes the next draw reads: first read joins RAM0, a change is patched */
u32 xbq_upload(u32 addr, u32 bytes);  /* user vertices: guest pointer to a contiguous replay UMA span */
void xbq_target(u32 phys, u32 bytes); /* a surface the replay draws into: never captured or patched */
/* xbp_nv2a_emit.c */
void xbq_begin(void);
void xbq_call(const char *name, const XbCpu *c);
f32x xbq_zscale(void);
/* xbp_nv2a_combiner.c */
void xbq_textures(void);
void xbq_combiners(void);
/* xbp_nv2a_xform.c: 0 when the bound vertex program or FVF is not known */
void xbq_vertex_reset(void);
int xbq_vertex(XbqVertex *v, u32 up_stride);
#endif
