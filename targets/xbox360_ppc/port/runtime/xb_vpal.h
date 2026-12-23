/* GPU bone palettes (tools/shader_vpal.py): a vertex shader the game made whose fetches read rows of another stream at an earlier fetch's value (skinning:
 * a few rows a bone, at each bone index) has a second HLSL text in which those fetches read the rows from Buffer<float4> xb_vpal (t19), by a descriptor
 * in cbuffer VPal (b5). Its mesh then keeps only the inputs read by vertex number, so a skinned mesh is converted once and drawn from its kept host
 * buffer in every frame after, and each palette goes up once, whatever passes draw it.
 * A game takes part with XB_VPAL in its xb_game.h; its build then has gen/vpal_table.c and vpal_dxbc.obj. xb_d3d_vpal.h chooses the draws and finds the rows
 * each palette needs, xb_gpu_vpal.h keeps the palettes, the descriptors and the host shaders. XB_GPU_SKIN=0 draws every one as before.
 * Nearest existing: xb_d3d_gpal.h (XB_GPU_PAL), which fills whole rows by a compute shader each frame and stays as the way for a shader with no variant */
#ifndef XB_VPAL_H
#define XB_VPAL_H
#include "xb.h"

#define XB_VPAL_SLOTS 16u

/* A shader's variant (vpal_table.c, by address as xb_shader_table): its inputs before and after, the original fetch of each primary input and of
 * each palette slot, the fetch and component each slot's index comes from, every fetch's static write mask, the text and its bytecode in xb_vpal_dxbc */
typedef struct {
    u32 addr;
    u8 n_in, n_prim, n_vpal;
    u8 prim_k[32], vpal_k[XB_VPAL_SLOTS], src_m[XB_VPAL_SLOTS], src_c[XB_VPAL_SLOTS], mask[32];
    const char *hlsl;
    u32 code_off, code_len;
} XbVpalInfo;
extern const XbVpalInfo xb_vpal_table[];
extern const unsigned xb_vpal_count;
extern const unsigned char xb_vpal_dxbc[];

/* One draw's palette slots: slot p reads 16 bytes at base + index * sz + off for index < lim, the (0,0,0,1) row past them; sel is the fetch's live
 * selects (12 bits) and bit 12 its round to nearest. lim is the highest index the mesh holds for that slot, plus one */
typedef struct {
    const XbVpalInfo *info;
    unsigned n;
    struct { u32 base, sz, off, lim, sel; } s[XB_VPAL_SLOTS];
} XbVpalDraw;

int xb_gpu_skin_check(void);                 /* XB_GPU_SKIN_CHECK=1 */
void xb_gpu_vpal_set(const XbVpalDraw *d);   /* xb_gpu.c: the next draw reads its palette fetches so; 0 after it */
#endif
