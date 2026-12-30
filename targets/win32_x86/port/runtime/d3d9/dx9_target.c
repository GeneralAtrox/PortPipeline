#include "dx9.h"

enum { DEPTH_SLOTS=4 };
typedef struct { ID3D11DepthStencilView *view; u32 w,h; } Depth;
typedef struct {
    ID3D11Texture2D *color;
    ID3D11RenderTargetView *rtv;
    Depth depth[DEPTH_SLOTS];
    u32 generation,bound;
    ID3D11ShaderResourceView *copy;
    ID3D11Texture2D *copy_texture; /* borrowed from copy */
    u32 sub,copy_sub;
    int gpu_dirty,mips_dirty;
} Target;
static Target targets[W_OBJECTS];
FFTexture n_cache[W_OBJECTS];

void n_discard(WObject *o)
{
    n_tags_drop(o);
    Target *t=targets+(o-w_objects);
    FF_DROP(t->copy); t->copy_texture=NULL;
    FF_DROP(t->rtv); FF_DROP(t->color); t->gpu_dirty=0;
    for (u32 i=0;i<DEPTH_SLOTS;++i) FF_DROP(t->depth[i].view);
    t->bound=0;
    ff_release(n_cache+(o-w_objects));
}

void n_purge(void)
{
    for (u32 i=0;i<W_OBJECTS;++i) n_discard(w_objects+i);
    n_blit_close();
    n_tags_close();
}

/* The only saves are the empty boot image and a single-use live
 * anchor immediately before historical replay. Move ownership to the
 * anchor so temporary draws cannot overwrite live depth or pending RTs. */
void n_state_targets(Snapshot *s)
{
    if (s->load) n_purge();
    SAVE(targets);
    SAVE(n_cache);
    if (!s->load) {
        memset(targets,0,sizeof targets);
        memset(n_cache,0,sizeof n_cache);
    }
}

/* D3D9 lets a target be smaller than its depth surface; D3D11 wants equal
 * sizes. Each size gets its own image, so drawing a small target leaves the
 * scene's depth intact. Images of different sizes don't share contents. */
static ID3D11DepthStencilView *depth_view(u32 w,u32 h)
{
    WObject *o=n_obj(nine.depth);
    Target *t=targets+(o-w_objects);
    u32 k=0;
    while (k+1<DEPTH_SLOTS && t->depth[k].view && (t->depth[k].w!=w || t->depth[k].h!=h)) ++k;
    t->bound=k;
    Depth *slot=t->depth+k;
    if (slot->view && slot->w==w && slot->h==h) return slot->view;
    FF_DROP(slot->view);
    D3D11_TEXTURE2D_DESC d={w,h,1,1,o->d3d9.format==80 ? DXGI_FORMAT_D16_UNORM : DXGI_FORMAT_D24_UNORM_S8_UINT,
        {1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_DEPTH_STENCIL,0,0};
    ID3D11Texture2D *z=NULL;
    HRESULT hr=ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&z);
    if (SUCCEEDED(hr)) hr=ID3D11Device_CreateDepthStencilView(g_gfx.dev,(ID3D11Resource *)z,NULL,&slot->view);
    FF_DROP(z);
    if (FAILED(hr)) return NULL;
    slot->w=w; slot->h=h;
    ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx,slot->view,D3D11_CLEAR_DEPTH,1,0);
    return slot->view;
}

/* A surface is a disposable view. The texture owns all faces and
 * levels, so releasing the view cannot lose a still-resident draw. */
static WObject *owner_of(WObject *o)
{
    return o->d3d9.parent ? n_obj(o->d3d9.parent) : o;
}

static Target *resident(WObject *o)
{
    Target *t=targets+(o-w_objects);
    Image9 s=o->d3d9;
    if (t->color && (t->gpu_dirty || t->generation==s.generation)) return t;
    int cube=o->type==N_CUBE;
    DXGI_FORMAT fmt=n_color_format(s.format);
    D3D11_TEXTURE2D_DESC d={s.w,s.h,s.levels,cube ? 6u : 1u,fmt,{1,0},
        D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,
        cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0};
    D3D11_SUBRESOURCE_DATA init[84];
    u32 count=d.ArraySize*s.levels;
    for (u32 i=0;i<count;++i) {
        Image9 m;
        u32 p=n_sub(o,i%s.levels,i/s.levels,&m);
        init[i]=(D3D11_SUBRESOURCE_DATA){w_ptr(p,n_slice(m),0),m.pitch,0};
    }
    if (s.usage&N_AUTOMIP) {
        d.MiscFlags|=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        d.MipLevels=0;
        if (!t->color && FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&t->color))) return NULL;
        ID3D11Texture2D_GetDesc(t->color,&d);
        t->mips_dirty=1;
    }
    if (!t->color) {
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,init,&t->color))) return NULL;
    } else for (u32 i=0;i<count;++i)
        ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx,(ID3D11Resource *)t->color,(i/s.levels)*d.MipLevels+i%s.levels,NULL,
            init[i].pSysMem,init[i].SysMemPitch,0);
    t->generation=s.generation;
    return t;
}

int n_gpu_dirty(WObject *o)
{
    return targets[owner_of(o)-w_objects].gpu_dirty;
}

int n_resident_texture(WObject *o,FFTexture *tex)
{
    Target *t=resident(o);
    if (!t) return 0;
    Image9 s=o->d3d9;
    u32 levels=s.levels-s.lod;
    if (tex->levels!=levels) ff_release(tex);
    if (!tex->srv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC d={0};
        d.Format=n_color_format(s.format);
        d.ViewDimension=o->type==N_CUBE ? D3D11_SRV_DIMENSION_TEXTURECUBE : D3D11_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MostDetailedMip=s.lod; d.Texture2D.MipLevels=s.usage&N_AUTOMIP ? UINT32_MAX : levels;
        if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)t->color,&d,&tex->srv))) return 0;
        tex->levels=levels;
    }
    if ((s.usage&N_AUTOMIP) && t->mips_dirty) {
        ID3D11DeviceContext_GenerateMips(g_gfx.ctx,tex->srv);
        t->mips_dirty=0;
    }
    if (tex->generation[0]!=s.generation) tex->hash=0;
    tex->generation[0]=s.generation;
    return 1;
}

/* A blit selects just one mip/face, independent of the sampler LOD. */
static ID3D11ShaderResourceView *copy_view(WObject *o)
{
    WObject *owner=owner_of(o);
    Target *t=o->va==nine.back ? targets+(o-w_objects) : resident(owner);
    if (!t) return NULL;
    ID3D11Texture2D *texture=o->va==nine.back ? g_gfx.frame : t->color;
    if (t->copy && t->copy_texture==texture && t->copy_sub==o->data) return t->copy;
    u32 face=owner->type==N_CUBE ? (o->data-owner->data)/(owner->bytes/6) : 0;
    u32 level=0;
    Image9 m;
    while (level<owner->d3d9.levels && n_sub(owner,level,face,&m)!=o->data) ++level;
    D3D11_SHADER_RESOURCE_VIEW_DESC d={.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DARRAY};
    d.Texture2DArray=(D3D11_TEX2D_ARRAY_SRV){level,1,face,1};
    FF_DROP(t->copy);
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)texture,&d,&t->copy)))
        return NULL;
    t->copy_texture=texture; t->copy_sub=o->data;
    return t->copy;
}

static ID3D11RenderTargetView *output(WObject *o)
{
    if (o->va==nine.back) return g_gfx.draw_rtv;
    Image9 s=o->d3d9;
    WObject *owner=owner_of(o);
    if (owner->locked || o->locked) return NULL;
    Target *t=resident(owner);
    if (!t) return NULL;
    if (!t->rtv || t->sub!=o->data) {
        FF_DROP(t->rtv);
        u32 face=owner->type==N_CUBE ? (o->data-owner->data)/(owner->bytes/6) : 0;
        u32 level=0;
        Image9 m;
        while (level<owner->d3d9.levels && n_sub(owner,level,face,&m)!=o->data) ++level;
        D3D11_RENDER_TARGET_VIEW_DESC d={0};
        d.Format=n_color_format(s.format);
        d.ViewDimension=owner->type==N_CUBE ? D3D11_RTV_DIMENSION_TEXTURE2DARRAY : D3D11_RTV_DIMENSION_TEXTURE2D;
        d.Texture2DArray=(D3D11_TEX2D_ARRAY_RTV){level,face,1};
        if (FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev,(ID3D11Resource *)t->color,&d,&t->rtv))) return NULL;
        t->sub=o->data;
    }
    n_cache[owner-w_objects].hash=0;
    t->gpu_dirty=t->mips_dirty=1;
    return t->rtv;
}

int n_target(void)
{
    if (!ff_begin(w_frames,32)) return 0;
    WObject *o=n_obj(nine.target);
    Image9 s=o->d3d9;
    int back=nine.target==nine.back;
    ID3D11DepthStencilView *z=NULL;
    if (nine.depth) {
        Image9 d=n_obj(nine.depth)->d3d9;
        if (d.w<s.w || d.h<s.h) return 0;
        z=depth_view(back ? g_gfx.draw_w : s.w,back ? g_gfx.draw_h : s.h);
        if (!z) return 0;
    }
    ID3D11RenderTargetView *rt=output(o);
    if (!rt) return 0;
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,1,&rt,z);
    return 1;
}

void n_clear(u32 flags,u32 color,float z,u32 stencil)
{
    ID3D11RenderTargetView *rt=nine.target==nine.back ? g_gfx.draw_rtv : targets[owner_of(n_obj(nine.target))-w_objects].rtv;
    float rgba[]={((color>>16)&255)/255.f,((color>>8)&255)/255.f,(color&255)/255.f,(color>>24)/255.f};
    if (flags&1) n_tags_clear(n_obj(nine.target));
    if (flags&1) ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx,rt,rgba);
    if (nine.depth && (flags&6)) {
        WObject *o=n_obj(nine.depth);
        UINT bits=(flags&2 ? D3D11_CLEAR_DEPTH : 0) | ((flags&4) && o->d3d9.format==75 ? D3D11_CLEAR_STENCIL : 0);
        Target *t=targets+(o-w_objects);
        if (bits) ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx,t->depth[t->bound].view,bits,z,(u8)stencil);
    }
}

int n_sync(WObject *o,int present)
{
    o=owner_of(o);
    Image9 *s=&o->d3d9;
    Target *t=targets+(o-w_objects);
    if (o->va==nine.back) {
        if (!ff_begin(w_frames,32)) return 0;
        return ff_read((u32 *)w_ptr(o->data,o->bytes,1),s->w,s->h,present);
    }
    if (!t->gpu_dirty) return 1;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t->color,&d);
    d.Usage=D3D11_USAGE_STAGING; d.BindFlags=d.MiscFlags=0; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *read=NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&read))) return 0;
    ID3D11Resource *r=(ID3D11Resource *)read;
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,0,NULL,NULL);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx,r,(ID3D11Resource *)t->color);
    for (u32 i=0;i<d.ArraySize*d.MipLevels;++i) {
        if (i%d.MipLevels>=s->levels) continue;
        Image9 level;
        u32 p=n_sub(o,i%d.MipLevels,i/d.MipLevels,&level);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx,r,i,D3D11_MAP_READ,0,&m))) { FF_DROP(read); return 0; }
        for (u32 y=0;y<level.h;++y)
            memcpy(w_ptr(p+y*level.pitch,level.pitch,1),(u8 *)m.pData+y*m.RowPitch,level.pitch);
        ID3D11DeviceContext_Unmap(g_gfx.ctx,r,i);
    }
    FF_DROP(read); t->gpu_dirty=0;
    t->generation=++s->generation;
    return 1;
}

u32 n_present(void)
{
    n_cursor_apply();
    WObject *o=n_obj(nine.back);
    const u32 *pixels=NULL;
    if (host_fixed_clock() || w_trace || o->locked) {
        if (!n_sync(o,1)) return BAD;
        pixels=(const u32 *)w_ptr(o->data,o->bytes,0);
    } else if (!ff_begin(w_frames,32) || !ff_read(NULL,o->d3d9.w,o->d3d9.h,1)) return BAD;
    n_tags_end();
    w_present_gpu(o->data,o->d3d9.w,o->d3d9.h,pixels);
    if (!o->locked) w_async_identity();
    return 0;
}

static int upload_back(const FFImage *b)
{
    u32 w=g_gfx.draw_w,h=g_gfx.draw_h;
    u32 *rgba=malloc((size_t)w*h*4);
    if (!rgba) return 0;
    for (u32 y=0;y<h;++y) for (u32 x=0;x<w;++x) {
        u32 c=ff_unpack(b,b->pixels+(y*b->height/h)*b->pitch+4*(x*b->width/w));
        rgba[y*w+x]=(c&0xff00ff00u)|((c&255)<<16)|((c>>16)&255);
    }
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,0,NULL,NULL);
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx,(ID3D11Resource *)g_gfx.draw,0,NULL,rgba,w*4,0);
    free(rgba);
    return 1;
}

static u32 sample(const FFImage *s,u32 x,u32 y)
{
    return ff_unpack(s,s->pixels+y*s->pitch+x*(s->bits/8));
}

/* Map destination pixel centres into the source rectangle and clamp
 * both taps to it. Eight fractional bits keep filtering deterministic. */
static u32 coordinate(u32 i,u32 count,u32 start,u32 end)
{
    int p=(int)(((u64)(2*i+1)*(end-start)*128)/count)-128;
    u32 maxval=(end-start-1)*256;
    return start*256+(p<0 ? 0 : (u32)p>maxval ? maxval : (u32)p);
}

static u32 linear(const FFImage *s,u32 x,u32 y)
{
    u32 u=x>>8,v=y>>8,fx=x&255,fy=y&255;
    u32 a=sample(s,u,v),b=sample(s,u+!!fx,v),c=sample(s,u,v+!!fy),d=sample(s,u+!!fx,v+!!fy);
    u32 value=0;
    for (u32 k=0;k<32;k+=8) {
        u32 top=((a>>k)&255)*(256-fx)+((b>>k)&255)*fx;
        u32 bottom=((c>>k)&255)*(256-fx)+((d>>k)&255)*fx;
        value|=((top*(256-fy)+bottom*fy+32768)>>16)<<k;
    }
    return value;
}

u32 n_copy(WObject *src,u32 sr,WObject *dst,u32 dr,int stretch)
{
    if (src==dst || src->locked || dst->locked || src->data==dst->data ||
        src->type!=N_SURF || dst->type!=N_SURF || (src->d3d9.usage&2) || (dst->d3d9.usage&2)) return BAD;
    if ((src->d3d9.parent && n_obj(src->d3d9.parent)->locked) ||
        (dst->d3d9.parent && n_obj(dst->d3d9.parent)->locked)) return BAD;
    FFImage a=n_pixels(src->d3d9,src->data,0),b=n_pixels(dst->d3d9,dst->data,1);
    u32 r[]={0,0,a.width,a.height},q[]={0,0,b.width,b.height};
    if (sr) memcpy(r,w_ptr(sr,16,0),16);
    if (dr) memcpy(q,w_ptr(dr,stretch ? 16 : 8,0),stretch ? 16 : 8);
    if (!stretch) { q[2]=q[0]+r[2]-r[0]; q[3]=q[1]+r[3]-r[1]; }
    if (r[0]>=r[2] || r[1]>=r[3] || r[2]>a.width || r[3]>a.height ||
        q[0]>=q[2] || q[1]>=q[3] || q[2]>b.width || q[3]>b.height) return BAD;
    if (g_scrub_pick_active && src->va==nine.back) n_tags_mirror(src,dst,r,q);
    int wide=src->d3d9.format>26 || dst->d3d9.format>26;
    if (wide && !stretch) {
        if (src->d3d9.format!=dst->d3d9.format || n_bc(src->d3d9.format) ||
            !n_sync(src,0) || !n_sync(dst,0)) return BAD;
        u32 bpp=a.bits/8;
        for (u32 y=0;y<r[3]-r[1];++y)
            memcpy((u8 *)b.pixels+(q[1]+y)*b.pitch+q[0]*bpp,
                a.pixels+(r[1]+y)*a.pitch+r[0]*bpp,(r[2]-r[0])*bpp);
        ++owner_of(dst)->d3d9.generation;
        n_tags_drop(dst);
        return 0;
    }
    if (stretch && (src->d3d9.usage&dst->d3d9.usage&1) && (wide || (!host_fixed_clock() && !w_trace))) {
        if (!ff_begin(w_frames,32)) return BAD;
        ID3D11ShaderResourceView *view=copy_view(src);
        if (!view) return BAD;
        ID3D11RenderTargetView *rt=output(dst);
        if (!rt || !n_blit(src,view,dst,rt,r,q,stretch,0)) return BAD;
        if (dst->va==nine.back && g_scrub_pick_active) n_blit_tags(src,r,q,0);
        return 0;
    }
    if (wide || !n_sync(src,0)) return BAD;
    /* A full overwrite never needs a prior backbuffer readback. */
    if (stretch && !dr && dst->va==nine.back) {
        if (!ff_begin(w_frames,32)) return BAD;
    } else if (!n_sync(dst,0)) return BAD;
    for (u32 y=q[1];y<q[3];++y) for (u32 x=q[0];x<q[2];++x) {
        u32 u=coordinate(x-q[0],q[2]-q[0],r[0],r[2]);
        u32 v=coordinate(y-q[1],q[3]-q[1],r[1],r[3]);
        u32 color=stretch==2 ? linear(&a,u,v) : sample(&a,(u+128)>>8,(v+128)>>8);
        ff_pack(&b,(u8 *)b.pixels+y*b.pitch+x*(b.bits/8),color);
    }
    if (dst->va==nine.back) {
        if (!upload_back(&b)) return BAD;
        if (g_scrub_pick_active) n_blit_tags(src,r,q,0);
    }
    n_discard(dst);
    ++(dst->d3d9.parent ? n_obj(dst->d3d9.parent) : dst)->d3d9.generation;
    return 0;
}

u32 n_fill(u32 va,u32 rect,u32 color)
{
    if (!va || (rect && !w_span(rect,16,0))) return BAD;
    WObject *o=n_obj(va);
    Image9 s=o->d3d9;
    WObject *owner=s.parent ? n_obj(s.parent) : o;
    if (o->type!=N_SURF || s.pool || s.format<21 || (s.format>26 && !(s.usage&1)) || o->locked || owner->locked ||
        (s.parent && !(s.usage&1))) return BAD;
    u32 r[]={0,0,s.w,s.h};
    if (rect) memcpy(r,w_ptr(rect,16,0),16);
    if (r[0]>=r[2] || r[1]>=r[3] || r[2]>s.w || r[3]>s.h) return BAD;
    if ((s.usage&1) && (s.format>26 || (!host_fixed_clock() && !w_trace))) {
        if (!ff_begin(w_frames,32)) return BAD;
        ID3D11RenderTargetView *rt=output(o);
        if (!rt) return BAD;
        n_tags_drop(o);
        if (!rect) {
            float rgba[]={((color>>16)&255)/255.f,((color>>8)&255)/255.f,(color&255)/255.f,(color>>24)/255.f};
            ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx,rt,rgba);
            return 0;
        }
        return n_blit(NULL,NULL,o,rt,r,r,0,color) ? 0 : BAD;
    }
    if (!n_sync(o,0)) return BAD;
    FFImage img=n_pixels(s,o->data,1);
    for (u32 y=r[1];y<r[3];++y) for (u32 x=r[0];x<r[2];++x)
        ff_pack(&img,(u8 *)img.pixels+y*s.pitch+x*(img.bits/8),color);
    if (va==nine.back && !upload_back(&img)) return BAD;
    n_discard(o);
    ++owner->d3d9.generation;
    return 0;
}
