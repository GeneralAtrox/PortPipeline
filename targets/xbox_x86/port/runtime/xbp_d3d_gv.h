/* --xbox-gpu-vertex on: a draw's vertex stage (fetch, transform, lighting, texture coordinates, vertex programs) runs
 * in a Direct3D 11 vertex shader that repeats the CPU path's operations in its order, so each vertex keeps its bits;
 * off (the default) keeps the CPU path, which stays the answer key. xbp_d3d_vsh_gv.h fills the record from the D3D8
 * state; xbp_d3d_gv_gpu.h uploads the raw vertices and draws. Shared by xbp_d3d_vsh.c and xbp_d3d_gpu.c. */
#ifndef XBP_D3D_GV_H
#define XBP_D3D_GV_H
typedef struct GvLight {
    f32x diffuse[4], ambient[4], position[4], dir[4], att[4]; /* position.w: range; dir: unit, directional; att.w: type bits */
} GvLight;
/* cbuffer GvDraw (b2). A program draw uploads only the head (in .. uvdiv, 512 bytes). */
typedef struct GvRecord {
    u32 in[16][4];  /* ring byte address of vertex 0 plus the offset, pitch, offset, type | 0x10000 when fetched */
    u32 flags[4];   /* x: 1 flip, 2 lit, 4 colour vertex, 8 viewport, 32 size attribute, 64 normal, 128 colour 1,
                     * 256 colour 2; y fog gen; z fog enable; w lights */
    f32x misc[4];   /* point size, target width, target height */
    f32x uvdiv[4][4];
    u32 pad_head[8]; /* [0]: ring byte address of the fixed function's texture matrices, then its lights;
                      * [1]: Hor+ widening on, [2], [3]: its x and y scales, [4], [5]: its centre terms (f32 bits) */
    f32x wvp[16], world[16], view[16], wv[16], tex[4][16], cof[3][4];
    u32 sources[4], coord[4], xf[4];
    f32x fog_plane[4], ambient[4], mat_diffuse[4], mat_ambient[4], mat_emissive[4];
    GvLight light[8];
} GvRecord;
typedef struct XbpGvDraw {
    GvRecord *record;
    void *vs;                   /* the ID3D11VertexShader for this program or declaration */
    int fixed;                  /* the fixed-function shader: the full record, no program constants */
    const u8 *base[16];         /* each fetched input's stream at the first uploaded vertex */
    u32 stride[16], span;       /* contiguous: base starts at the lowest index, span includes the highest */
    const u16 *gather;          /* sparse: these source vertices (base at vertex 0), indices already remapped */
    u32 gathered, vc_hi;
    int retry;                  /* raw upload failed before submission, retry with CPU vertices */
    int scene;                  /* Hor+: the CPU path's perspective() holds, so a full-size target widens it */
    const XbpHv *check;         /* measurement only (XBP_GV_CHECK): the CPU path's vertices */
} XbpGvDraw;
int xbp_gv_on(void);      /* now: the C key's live choice (xbp_readout.h), else xbp_gv_default */
int xbp_gv_default(void); /* the start's: --xbox-gpu-vertex, else a play run's menu choice, else off */
extern XbpGvDraw *g_xbp_gv; /* set by the vertex stage around one submit */
int xbp_gv_ready(void);
void *xbp_gv_request(const char *body, int fixed); /* body: in0 .. in15, then a program's vs_gv (fixed: the fixed one's) */
void *xbp_gv_vs(void *shader, int *pending); /* its vertex shader once made (xbp_d3d_gv_cache.h); NULL while it is made, or failed */
#endif
