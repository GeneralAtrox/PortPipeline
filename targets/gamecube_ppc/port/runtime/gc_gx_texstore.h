/* The decoded textures the GX cache keeps, and the surfaces they are drawn from (gc_gx_texstore.c).
 * Nearest existing: gc_rewind_gpu.h's EfbTex, the EFB copies, which are found by address alone. */
#ifndef GC_GX_TEXSTORE_H
#define GC_GX_TEXSTORE_H
#include "gc_gx_dev.h"

/* What names a decoded picture besides its image bytes. The palette is its bytes, not its place in TMEM: a game loads
 * one palette at several places, and several palettes in turn at one. No padding: compared as memory. */
typedef struct GxTexKey {
    u32 addr, fmt, w, h, tlut, levels; /* tlut: a palette's entry format */
    u64 phash;
} GxTexKey;

typedef struct Tex {
    GxTexKey k;
    u64 hash;  /* image and palette bytes */
    u64 stamp; /* gc_pages_stamp when hash was taken */
    u32 checked, frame, bytes; /* the epoch hash was last known right in; the frame it was last drawn in */
    int solid;
    u16 next, older, newer; /* its bucket's chain (or the free list); least to most recently drawn */
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
} Tex;

u64 gx_tex_hash(const u8 *p, u32 n);
/* The entry for a key, new (no srv, nothing known) if there was none; it is now the most recently drawn */
Tex *gx_store_get(const GxTexKey *key, u32 frame);
int gx_store_surface(Tex *t); /* a surface of its size that nothing else reads, to upload into */
void gx_store_clear(void);
u32 gx_store_count(void);
void gx_store_report(void);
/* RGBA8 surfaces kept for reuse. give drops the caller's references; the last holder's surface goes to the pool */
int gx_surface_take(u32 w, u32 h, u32 levels, ID3D11Texture2D **tex, ID3D11ShaderResourceView **srv);
int gx_surface_held(ID3D11ShaderResourceView *srv); /* something besides the caller still shows it */
void gx_surface_give(ID3D11Texture2D **tex, ID3D11ShaderResourceView **srv);
#endif
