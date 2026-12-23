/* The display EFB's draws, kept until something reads or changes that target, then drawn in one go: one vertex upload
 * and one render target bind for a run of draws, instead of leaving the native EFB and coming back for every batch.
 * Nearest existing: gc_gx_submit.c batches the vertices of draws with one state; this batches passes of such draws. */
#ifndef GC_GX_PASS_H
#define GC_GX_PASS_H
#include "gc_gx_dev.h"

typedef struct GxPacket {
    GxPipeline state; /* rt unused: logic says which; srv: what the display pass samples, a reference held on each */
    D3D11_VIEWPORT view;
    D3D11_RECT box;
    u32 first, count; /* vertices */
    u32 words;        /* the TEV constants: a set's number */
    u8 logic;         /* into the target's integer view */
    u8 mirrors;       /* bit n: map n samples a display copy of the EFB */
} GxPacket;

int gx_pass_full(void);    /* flush before the next draw is bound: the room left is only for draws already queued */
int gx_pass_pending(void);
/* serial: equal for equal words; between: the same vertices at the in-between moment, or NULL */
void gx_pass_add(const GxPacket *p, const u32 *words, u32 serial, const GxVtx *v, const GxVtx *between);
void gx_pass_flush(void);  /* the context's bindings are unknown after it: gx_submit_sync, which knows that, calls it */
void gx_pass_drop(void);   /* forgets the draws: their target is gone */
void gx_pass_report(void);

/* gc_gx_display.c: where a packet goes, and what it samples in the in-between picture */
ID3D11RenderTargetView *gx_display_target(int logic, int between, ID3D11DepthStencilView **depth);
void gx_between_views(const GxPacket *p, ID3D11ShaderResourceView *views[8]);
#endif
