#include "ffp.h"
#include "frame_diag.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static ID3D11DepthStencilView *depth;
static ID3D11Texture2D *staging;
static ID3D11RenderTargetView *target; /* set with depth, or NULL */
static u32 readbacks;
u32 ff_readbacks(void) { return readbacks; }
static u32 width,height,precision,started;

void ff_frame_close(void)
{
    ff_unbind();
    target=NULL;
    FF_DROP(staging); FF_DROP(depth);
    width=height=precision=started=0;
}

/* Consumers outside the DX7 draw loop include clears, reads, snapshots
 * and D3D9 render targets. They must see every preceding triangle. */
int ff_begin(u32 frame,u32 bits)
{
    ff_flush();
    return ff_begin_draw(frame,bits);
}

int ff_begin_draw(u32 frame,u32 bits)
{
    if (!g_gfx.dev && (!g_gfx.headless || !gfx_init())) return 0;
    if (width!=g_gfx.draw_w || height!=g_gfx.draw_h || precision!=bits) {
        ff_frame_close();
        width=g_gfx.draw_w; height=g_gfx.draw_h; precision=bits;
    }
    if (!depth) {
        D3D11_TEXTURE2D_DESC d={width,height,1,1,bits==16 ? DXGI_FORMAT_D16_UNORM :
            bits==24 ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_D32_FLOAT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_DEPTH_STENCIL,0,0};
        ID3D11Texture2D *z=NULL;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&z))) return 0;
        HRESULT hr=ID3D11Device_CreateDepthStencilView(g_gfx.dev,(ID3D11Resource *)z,NULL,&depth);
        FF_DROP(z);
        if (FAILED(hr)) return 0;
        ff_clear(3,0,1,0);
    }
    if (!started) {
        g_scrub_near_high=0;
        scrub_pick_poll(frame);
        scrub_pick_begin_frame(width,height);
        scrub_pick_set_view_rect(0,0,g_gfx.frame_w,g_gfx.frame_h);
        started=1;
    }
    if (target!=g_gfx.draw_rtv || g_scrub_pick_active) {
        ff_unbind();
        target=g_gfx.draw_rtv;
        ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,1,&target,depth);
    }
    return 1;
}

void ff_clear(u32 flags,u32 color,float z,u32 stencil)
{
    ff_flush();
    float rgba[]={((color>>16)&255)/255.f,((color>>8)&255)/255.f,(color&255)/255.f,(color>>24)/255.f};
    if (flags&1) ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx,g_gfx.draw_rtv,rgba);
    if (flags&2) ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx,depth,D3D11_CLEAR_DEPTH,z,(u8)stencil);
}

/* Resolve at output resolution. CPU locks and history sample the guest grid. */
int ff_read(u32 *xrgb,u32 w,u32 h,int present)
{
    ID3D11DeviceContext *c=g_gfx.ctx;
    ff_unbind();
    target=NULL;
    ID3D11DeviceContext_OMSetRenderTargets(c,0,NULL,NULL);
    gfx_resolve();
    if (present) {
        scrub_pick_end_frame();
        started=0;
    }
    /* A present without a CPU consumer ends the draw just like a
     * captured frame, but leaves the resolved texture on the GPU. */
    if (!xrgb) return present;
    if (!staging) {
        D3D11_TEXTURE2D_DESC d={g_gfx.frame_w,g_gfx.frame_h,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,
            {1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&staging))) return 0;
    }
    ++readbacks;
    ID3D11DeviceContext_CopyResource(c,(ID3D11Resource *)staging,(ID3D11Resource *)g_gfx.frame);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(ID3D11DeviceContext_Map(c,(ID3D11Resource *)staging,0,D3D11_MAP_READ,0,&map))) return 0;
    /* Divide once per column, not once per pixel. Bound the local table
     * and retain the original expression for unusually wide surfaces. */
    u32 column[4096];
    if (w<=4096) for (u32 x=0;x<w;++x) column[x]=x*g_gfx.frame_w/w;
    for (u32 y=0;y<h;++y) {
        u32 *out=xrgb+(size_t)y*w;
        const u32 *p=(const u32 *)((u8 *)map.pData+(u64)y*g_gfx.frame_h/h*map.RowPitch);
        if (w==g_gfx.frame_w) for (u32 x=0;x<w;++x) {
            u32 v=p[x];
            out[x]=((v&255)<<16)|(v&0xff00)|((v>>16)&255);
        } else for (u32 x=0;x<w;++x) {
            u32 v=p[w<=4096 ? column[x] : x*g_gfx.frame_w/w];
            out[x]=((v&255)<<16)|(v&0xff00)|((v>>16)&255);
        }
    }
    ID3D11DeviceContext_Unmap(c,(ID3D11Resource *)staging,0);
    return 1;
}

/* The frame as drawn, which a window makes larger than the guest's picture. */
int ff_shot(const char *path)
{
    u32 w=g_gfx.frame_w,h=g_gfx.frame_h,*p=malloc((size_t)w*h*4);
    int ok=p && ff_read(p,w,h,0);
    if (ok) for (u32 i=0;i<w*h;++i) p[i]=0xff000000u|((p[i]&255)<<16)|(p[i]&0xff00)|(p[i]>>16);
    ok=ok && frame_write_bmp(path,p,w,h);
    free(p);
    return ok;
}

/* The frame has the shape of the guest's mode, whichever the window has. The
 * game chooses that mode, so nothing is stretched and its picture and the
 * pointer cover the whole frame. */
void ff_shape(u32 gw,u32 gh)
{
    double w=g_gfx.frame_w,h=g_gfx.frame_h;
    if (!g_gfx.frame || !gw || !gh) return;
    if (fabs(w-h*gw/gh)>1 && fabs(h-w*gh/gw)>1) {
        char shape[32];
        sprintf_s(shape,sizeof shape,"%u:%u",gw,gh);
        gfx_lock(); gfx_set_aspect(shape); gfx_unlock();
    }
    g_gfx.wide_k=g_gfx.tall_k=1;
}

/* A historical pick temporarily borrows the shared frame and context.
 * Retain the live depth surface and a device-local copy of the colour. */
int ff_park(int restore)
{
    static ID3D11Texture2D *saved;
    static ID3D11DepthStencilView *live_z;
    static u32 live_bits;
    if (!g_gfx.draw) return 0;
    ID3D11DeviceContext *c=g_gfx.ctx;
    ff_unbind();
    target=NULL;
    ID3D11DeviceContext_OMSetRenderTargets(c,0,NULL,NULL);
    if (!restore) {
        D3D11_TEXTURE2D_DESC desc;
        ID3D11Texture2D_GetDesc(g_gfx.draw,&desc);
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&desc,NULL,&saved))) return 0;
        ID3D11DeviceContext_CopyResource(c,(ID3D11Resource *)saved,(ID3D11Resource *)g_gfx.draw);
        live_z=depth; depth=NULL;
        live_bits=precision;
    } else {
        ff_frame_close();
        depth=live_z; live_z=NULL;
        width=g_gfx.draw_w; height=g_gfx.draw_h; precision=live_bits;
        ID3D11DeviceContext_CopyResource(c,(ID3D11Resource *)g_gfx.draw,(ID3D11Resource *)saved);
        FF_DROP(saved);
        gfx_resolve();
    }
    return 1;
}
