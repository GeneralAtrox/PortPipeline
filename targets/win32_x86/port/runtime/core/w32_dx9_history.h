/* Compiled with dx9_target.c. A periodic checkpoint owns independent GPU
 * copies, never the live pack's borrowed views, caches or query pointers. */
typedef struct {
    u32 index,generation,bound;
    ID3D11Texture2D *color,*depth[DEPTH_SLOTS];
} SavedTarget;
typedef struct WGpu {
    ID3D11Texture2D *draw;
    NQueries *queries;
    u32 width,height,count;
    SavedTarget saved[1];
} WGpu;

/* Retired copies serve the next checkpoint: creating one costs far more
 * than recording its GPU copy. */
enum { SPARE_TEXTURES=32 };
static ID3D11Texture2D *spare_texture[SPARE_TEXTURES];
static ID3D11Device *spare_device;

static void retire_texture(ID3D11Texture2D **slot)
{
    ID3D11Texture2D *t=*slot;
    *slot=NULL;
    if (!t) return;
    for (u32 i=0;i<SPARE_TEXTURES && spare_device==g_gfx.dev;++i)
        if (!spare_texture[i]) { spare_texture[i]=t; return; }
    ID3D11Texture2D_Release(t);
}

static ID3D11Texture2D *reuse_texture(const D3D11_TEXTURE2D_DESC *want)
{
    if (spare_device!=g_gfx.dev) {
        for (u32 i=0;i<SPARE_TEXTURES;++i) FF_DROP(spare_texture[i]);
        spare_device=g_gfx.dev;
    }
    for (u32 i=0;i<SPARE_TEXTURES;++i) if (spare_texture[i]) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(spare_texture[i],&d);
        if (memcmp(&d,want,sizeof d)) continue;
        ID3D11Texture2D *t=spare_texture[i];
        spare_texture[i]=NULL;
        return t;
    }
    return NULL;
}

static ID3D11Texture2D *duplicate_texture(ID3D11Texture2D *source,size_t *bytes)
{
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(source,&d);
    ID3D11Texture2D *result=reuse_texture(&d);
    if (!result && FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&result))) return NULL;
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,(ID3D11Resource *)result,(ID3D11Resource *)source);
    for (u32 i=0;i<d.MipLevels;++i) {
        *bytes+=(size_t)d.Width*d.Height*d.ArraySize*(d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4)*d.SampleDesc.Count;
        if (d.Width>1) d.Width/=2;
        if (d.Height>1) d.Height/=2;
    }
    return result;
}

void w_gpu_drop(Snapshot *s)
{
    WGpu *g=s->gpu;
    if (!g) return;
    retire_texture(&g->draw);
    n_queries_drop(g->queries);
    for (u32 i=0;i<g->count;++i) {
        retire_texture(&g->saved[i].color);
        for (u32 j=0;j<DEPTH_SLOTS;++j) retire_texture(&g->saved[i].depth[j]);
    }
    free(g);
    s->gpu=NULL;
}

int w_gpu_save(Snapshot *s,size_t *bytes)
{
    /* An open query interval spans this Present and cannot be shared. */
    if (nine.active_queries || nine.recording) return 0;
    u32 count=0;
    for (u32 i=0;i<w_object_count;++i)
        if (targets[i].gpu_dirty || targets[i].depth[0].view) ++count;
    size_t n=sizeof(WGpu)+count*sizeof(SavedTarget);
    WGpu *g=calloc(1,n);
    if (!g) return 0;
    *bytes+=n;
    s->gpu=g;
    g->queries=n_queries_share(bytes);
    if (!g->queries) goto fail;
    if (g_gfx.draw) {
        g->width=g_gfx.draw_w; g->height=g_gfx.draw_h;
        g->draw=duplicate_texture(g_gfx.draw,bytes);
        if (!g->draw) goto fail;
    }
    for (u32 i=0;i<w_object_count;++i) {
        Target *t=targets+i;
        if (!t->gpu_dirty && !t->depth[0].view) continue;
        SavedTarget *p=g->saved+g->count++;
        p->index=i; p->generation=t->generation;
        if (t->gpu_dirty) {
            p->color=duplicate_texture(t->color,bytes);
            if (!p->color) goto fail;
        }
        /* A smaller target can share the D3D9 depth surface. Preserve
         * both its depth and the scene depth across a checkpoint. */
        p->bound=t->bound;
        for (u32 j=0;j<DEPTH_SLOTS;++j) if (t->depth[j].view) {
            ID3D11Resource *r;
            ID3D11DepthStencilView_GetResource(t->depth[j].view,&r);
            p->depth[j]=duplicate_texture((ID3D11Texture2D *)r,bytes);
            FF_DROP(r);
            if (!p->depth[j]) goto fail;
        }
    }
    return 1;
fail:
    w_gpu_drop(s);
    return 0;
}

int w_gpu_compatible(Snapshot *s)
{
    WGpu *g=s->gpu;
    if (!g->draw) return !g_gfx.draw;
    if (!g_gfx.draw || g->width!=g_gfx.draw_w || g->height!=g_gfx.draw_h) return 0;
    D3D11_TEXTURE2D_DESC a,b;
    ID3D11Texture2D_GetDesc(g->draw,&a);
    ID3D11Texture2D_GetDesc(g_gfx.draw,&b);
    return a.Format==b.Format && a.SampleDesc.Count==b.SampleDesc.Count &&
        a.SampleDesc.Quality==b.SampleDesc.Quality;
}

void w_gpu_state(Snapshot *s)
{
    SAVE(nine);
    n_cursor_state(s);
    if (!s->load) return;
    WGpu *g=s->gpu;
    scrub_pick_close(); /* retire the historical pick before live draws */
    n_queries_restore(g->queries);
    n_purge();
    n_forget();
    if (!g->draw) return;
    ff_frame_close();
    if (!ff_begin(w_frames,32)) w_fail("checkpoint back buffer",0);
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,0,NULL,NULL);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,(ID3D11Resource *)g_gfx.draw,(ID3D11Resource *)g->draw);
    gfx_resolve();
    size_t bytes=0;
    for (u32 i=0;i<g->count;++i) {
        SavedTarget *p=g->saved+i;
        Target *t=targets+p->index;
        *t=(Target){0};
        if (p->color) {
            t->color=duplicate_texture(p->color,&bytes);
            if (!t->color) w_fail("checkpoint color",p->index);
            t->gpu_dirty=1;
            t->generation=p->generation; t->mips_dirty=1;
        }
        t->bound=p->bound;
        for (u32 j=0;j<DEPTH_SLOTS;++j) if (p->depth[j]) {
            Depth *slot=t->depth+j;
            D3D11_TEXTURE2D_DESC d;
            ID3D11Texture2D_GetDesc(p->depth[j],&d);
            ID3D11Texture2D *z=duplicate_texture(p->depth[j],&bytes);
            if (!z || FAILED(ID3D11Device_CreateDepthStencilView(g_gfx.dev,(ID3D11Resource *)z,NULL,&slot->view)))
                w_fail("checkpoint depth",p->index);
            slot->w=d.Width; slot->h=d.Height;
            FF_DROP(z);
        }
    }
}
