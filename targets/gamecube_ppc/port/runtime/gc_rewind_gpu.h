/* GPU-only copies are immutable while retained by a checkpoint. */
#ifndef GC_REWIND_GPU_H
#define GC_REWIND_GPU_H
#include "gc_gx_display.h"
#define EFB_SLOTS 64u
typedef struct EfbTex {
    u32 addr, w, h, view; /* view: copy_view, and bits 4..5 the EFB's format (gx_tex_prec) */
    u32 real; /* the copy's texture format (BP 0x52 bits 3..6 decoded) */
    u64 sig, full; /* first 64 bytes and entire footprint at copy time (full = 0 for restored packs) */
    u64 stamp; /* gc_pages_stamp of the footprint when full was last right */
    u32 n, checked; /* checked: the frame full was last compared in */
    u32 seg, row, rows, half, gen; /* a tile row's bytes, the stride between rows (0: not known), rows, scaled down */
    u32 ctl;  /* BP 0x52 */
    u8 *dirty; /* a bit per 32-byte tile of its rows the game stored to since; NULL: not known (a pack's) */
    u32 pg0, pg1; /* the MEM1 pages it is counted on in gc_efb_pages (pg1 0: none) */
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    int shared;
} EfbTex;
typedef struct DisplayCopy {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *view;
    u32 w, h;
    int shared;
} DisplayCopy;
EfbTex *gx_rewind_textures(int invalidate);
DisplayCopy *gx_rewind_display(ID3D11Texture2D **surface, int invalidate);
#endif
