/* Included only by the generated w32_pack_reg.c. */
#include "w32_packs.h"
#include "w32_history.h"
#define W32_REGISTER
const Descriptor w_registry_entries[A_count]={
#define API(d,n,c,g) [A_##n]={#d ".dll",#n,c,w_##g},
#include "w32_api.inc"
#undef API
};
const WPack *const w_packs[]={
#define W32_PACK(name) &w_pack_##name,
#include "w32_active.inc"
#undef W32_PACK
    NULL
};

void w_state_packs(Snapshot *s)
{
    for (u32 i=0;w_packs[i];++i) {
#ifdef W32_HAS_D3D9
        if (s->pages && w_packs[i]==&w_pack_d3d9) { w_gpu_state(s); continue; }
#endif
        if (w_packs[i]->state) w_packs[i]->state(s);
    }
}

#ifdef W32_HAS_D3D9
#include "d3d9/dx9.h"
#endif
#ifdef W32_HAS_D3D7
#include "d3d7/dx7.h"
#endif
#ifdef W32_HAS_D3DX9
int x_open(void);
#endif

int w_pack_checkpoint(void)
{
#ifdef W32_HAS_GL
    return 0; /* the GL anchor transfers live context ownership */
#else
#ifdef W32_HAS_D3D9
    if (nine.active_queries || nine.recording) return 0;
#endif
#ifdef W32_HAS_D3D7
#ifdef W32_HAS_D3D9
    if (dx.device) return 0; /* mixed renderer: the snapshot belongs to D3D9 */
#else
    if (dx.scene || (dx.device && (!g_gfx.draw || !dx.target ||
        w_object(dx.target,DX_SURFACE)->data!=w_display.addr))) return 0;
#endif
#endif
#ifdef W32_HAS_D3DX9
    if (x_open()) return 0;
#endif
    return 1;
#endif
}

#if !defined(W32_HAS_D3D7) && !defined(W32_HAS_D3D9)
int w_gpu_save(Snapshot *s,size_t *size) { (void)s; (void)size; return 1; }
int w_gpu_compatible(Snapshot *s) { (void)s; return 1; }
void w_gpu_drop(Snapshot *s) { (void)s; }
void w_gpu_state(Snapshot *s) { (void)s; }
#endif
#ifndef W32_HAS_AUDIO
void w_audio_report(void) {}
#endif
#ifndef W32_HAS_GDI
u32 w_gdi(WApi api,const u32 *args) { (void)api; (void)args; return 0; }
u32 w_load_bitmap(u32 n,u32 w,u32 h,u32 f) { (void)n; (void)w; (void)h; (void)f; return w_error(120); }
u32 w_surface_dc(WObject *o,int acquire) { (void)o; (void)acquire; return 0; }
#endif
#ifndef W32_HAS_D3D7
u32 w_dx7(WApi api,const u32 *args) { (void)api; (void)args; return 0; }
#endif
#ifndef W32_HAS_GL
u32 w_gl_format(WApi api,const u32 *args) { (void)api; (void)args; return 0; }
#endif
#ifndef W32_HAS_D3D_COMMON
#include "d3d_common/ffp.h"
int ff_park(int restore) { (void)restore; return 0; }
int ff_shot(const char *path) { (void)path; return 0; }
int ff_read(u32 *p,u32 w,u32 h,int mode) { (void)p; (void)w; (void)h; (void)mode; return 0; }
void ff_shape(u32 w,u32 h) { (void)w; (void)h; }
#endif

#if defined(W32_HAS_D3D7) && !defined(W32_HAS_D3D9)
#include "d3d7/dx7.h"

/* D3D7 keeps its surface data in guest memory except for the shared
 * back buffer and depth surface. Never borrow the historical pick anchor.
 * Keep the snapshot independent even after the live device is released. */
typedef struct WGpu {
    ID3D11Texture2D *color,*depth;
    D3D11_TEXTURE2D_DESC desc;
} WGpu;

void w_gpu_drop(Snapshot *s)
{
    WGpu *g=s->gpu;
    if (!g) return;
    FF_DROP(g->color);
    FF_DROP(g->depth);
    free(g);
    s->gpu=NULL;
}

static ID3D11Resource *bound_depth(void)
{
    ID3D11DepthStencilView *view=NULL;
    ID3D11Resource *resource=NULL;
    ID3D11DeviceContext_OMGetRenderTargets(g_gfx.ctx,0,NULL,&view);
    if (view) ID3D11DepthStencilView_GetResource(view,&resource);
    FF_DROP(view);
    return resource;
}

int w_gpu_save(Snapshot *s,size_t *bytes)
{
    if (!dx.device) return 1;
    WGpu *g=calloc(1,sizeof *g);
    if (!g) return 0;
    s->gpu=g;
    ID3D11Texture2D_GetDesc(g_gfx.draw,&g->desc);
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&g->desc,NULL,&g->color)) ||
        !ff_begin(w_frames,dx.depth)) goto fail;
    ID3D11Resource *z=bound_depth();
    if (!z) goto fail;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)z,&d);
    HRESULT hr=ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&g->depth);
    if (SUCCEEDED(hr)) ID3D11DeviceContext_CopyResource(g_gfx.ctx,(ID3D11Resource *)g->depth,z);
    FF_DROP(z);
    if (FAILED(hr)) goto fail;
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,(ID3D11Resource *)g->color,(ID3D11Resource *)g_gfx.draw);
    *bytes+=sizeof *g+(size_t)d.Width*d.Height*(d.Format==DXGI_FORMAT_D16_UNORM ? 2 : 4)+
        (size_t)g->desc.Width*g->desc.Height*g->desc.SampleDesc.Count*
        (g->desc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4);
    return 1;
fail:
    w_gpu_drop(s);
    return 0;
}

int w_gpu_compatible(Snapshot *s)
{
    if (!s->gpu) return !dx.device;
    if (!g_gfx.draw || !dx.device) return 0;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(g_gfx.draw,&d);
    return !memcmp(&d,&s->gpu->desc,sizeof d);
}

void w_gpu_state(Snapshot *s)
{
    if (!s->gpu) return;
    scrub_pick_close();
    /* The pack loader has closed the old frame and released texture caches. */
    if (!ff_begin(w_frames,dx.depth)) w_fail("checkpoint D3D7 frame",0);
    ID3D11Resource *z=bound_depth();
    if (!z) w_fail("checkpoint D3D7 depth",0);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,z,(ID3D11Resource *)s->gpu->depth);
    FF_DROP(z);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,(ID3D11Resource *)g_gfx.draw,(ID3D11Resource *)s->gpu->color);
    gfx_resolve();
}
#endif
