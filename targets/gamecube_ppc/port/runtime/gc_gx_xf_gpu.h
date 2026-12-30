/* XF vertex stage for the native EFB and display mirror. */
#ifndef GC_GX_XF_GPU_H
#define GC_GX_XF_GPU_H
#include "gc_gx_dev.h"

extern int gx_xf_gpu;
int gx_xf_supported(void);
/* 1 only if no vertex can reach the native or display picture (gc_gx_xf_cull.c) */
int gx_xf_outside(const GxIn *in, u32 count, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc);
void gx_xf_reserve(u32 count, u32 n); /* before binding the draw's state: may finish everything pending */
int gx_xf_upload(const GxIn *in, u32 count, const u32 *indices, u32 n, const D3D11_VIEWPORT *vp, int fx, int fy);
void gx_xf_commit(const D3D11_RECT *sc);
void gx_xf_flush(void);
void gx_xf_drop(void);
void gx_xf_input(int display); /* the shader, its buffers and the pass's projection switch */
void gx_submit_xf(u32 first, u32 n, u32 vertex, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc);

/* Each draw's XF state in a table of four-word rows (gc_gx_xf_table.c) */
#define GX_XF_ROWS 65536u      /* a record keeps 16-bit row numbers */
int gx_xf_table_room(void);    /* another draw fits, whatever it changes */
void gx_xf_table_reset(void);  /* the rows' contents are gone */
u32 gx_xf_record(u32 (*rows)[4], const GxIn *in, u32 count, const D3D11_VIEWPORT *vp, int fx, int fy);
#endif
