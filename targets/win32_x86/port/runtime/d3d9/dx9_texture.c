/* Guest storage uses D3D9 byte pitches even for the final 1x1 BC mip.
 * Expand only on a cache miss. All faces share one generation. */
#include "dx9.h"

u32 n_bc(u32 f)
{
    /* DXT2/4 retain premultiplied RGB. The sampler uses the same BC2/3
     * storage as DXT3/5, while GetDesc and DDS copies keep the guest FourCC. */
    u32 code=(f>>24)-'0';
    return (f&0xffffff)==0x545844 && code>=1 && code<=5 ? code : 0;
}

u32 n_pitch(u32 f,u32 w)
{
    u32 bc=n_bc(f);
    if (bc) return ((w+3)/4)*(bc==1 ? 8 : 16);
    if (f==50) return w;
    if (f==111) return 2*w;
    if (f==113) return 8*w;
    if (f==63 || f==112 || f==114) return 4*w;
    if (f==21 || f==22 || f==62 || f==75) return 4*w;
    return ((f>=23 && f<=26) || f==51 || f==60 || f==61 || f==80) ? 2*w : 0;
}

u32 n_slice(Image9 s)
{
    return s.pitch*(n_bc(s.format) ? (s.h+3)/4 : s.h);
}

void n_pack(const FFImage *dst,u8 *p,u32 argb)
{
    if (dst->mask[0]!=255) { ff_pack(dst,p,argb); return; }
    u32 r=(argb>>16)&255,g=(argb>>8)&255,b=argb&255;
    *p=(u8)((77*r+150*g+29*b+128)>>8);
    if (dst->bits==16) p[1]=(u8)(argb>>24);
}

int n_expand(FFImage *img,Image9 m,u32 p,u32 bc)
{
    const u8 *src=w_ptr(p,n_slice(m)*m.d,0);
    u32 *dst=malloc((size_t)m.w*m.h*m.d*4);
    if (!dst) return 0;
    img->pixels=(const u8 *)dst; img->pitch=(s32)m.w*4;
    for (u32 z=0;z<m.d;++z) for (u32 y=0;y<m.h;y+=4) for (u32 x=0;x<m.w;x+=4) {
        u32 pixels[16];
        ff_block(src,bc,pixels);
        src+=bc==1 ? 8 : 16;
        for (u32 j=0;j<4 && y+j<m.h;++j) for (u32 i=0;i<4 && x+i<m.w;++i)
            dst[(z*m.h+y+j)*m.w+x+i]=pixels[j*4+i];
    }
    return 1;
}

/* D3D11 accepts complete BC chains when the selected base level is
 * block-aligned. Avoid expanding the common managed 2D/cube case. */
static int compressed(WObject *o,FFTexture *tex,u32 bc,u32 n,int cube)
{
    D3D11_SUBRESOURCE_DATA levels[84];
    Image9 m;
    for (u32 i=0;i<n*(cube ? 6u : 1u);++i) {
        u32 p=n_sub(o,o->d3d9.lod+i%n,i/n,&m);
        levels[i]=(D3D11_SUBRESOURCE_DATA){w_ptr(p,n_slice(m),0),m.pitch,0};
    }
    n_sub(o,o->d3d9.lod,0,&m);
    DXGI_FORMAT fmt=bc==1 ? DXGI_FORMAT_BC1_UNORM : bc<=3 ? DXGI_FORMAT_BC2_UNORM : DXGI_FORMAT_BC3_UNORM;
    D3D11_TEXTURE2D_DESC d={m.w,m.h,n,cube ? 6u : 1u,fmt,{1,0},D3D11_USAGE_IMMUTABLE,
        D3D11_BIND_SHADER_RESOURCE,0,cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0};
    ID3D11Texture2D *image=NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,levels,&image))) return 0;
    ff_release(tex);
    HRESULT hr=ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)image,NULL,&tex->srv);
    FF_DROP(image);
    if (FAILED(hr)) return 0;
    tex->levels=n;
    for (u32 i=0;i<n;++i) tex->generation[i]=m.generation;
    return 1;
}

/* Bump maps store signed U and V, and optional unsigned luminance.
 * Preserve negative samples through filtering, including cube and volume mips. */
static float snorm(u32 bits,u32 sign)
{
    int v=(int)(bits&(2*sign-1));
    if (bits&sign) v-=(int)(2*sign);
    return v==-(int)sign ? -1.f : (float)v/(sign-1);
}

static int vectors(WObject *o,FFTexture *tex,FFImage *images,u32 n,u32 depth,int cube)
{
    Image9 m;
    n_sub(o,o->d3d9.lod,0,&m);
    ID3D11Resource *resource;
    if (depth) {
        D3D11_TEXTURE3D_DESC d={m.w,m.h,depth,n,DXGI_FORMAT_R32G32B32A32_FLOAT,
            D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
        ID3D11Texture3D *vol=NULL;
        if (FAILED(ID3D11Device_CreateTexture3D(g_gfx.dev,&d,NULL,&vol))) return 0;
        resource=(ID3D11Resource *)vol;
    } else {
        D3D11_TEXTURE2D_DESC d={m.w,m.h,n,cube ? 6u : 1u,DXGI_FORMAT_R32G32B32A32_FLOAT,
            {1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0};
        ID3D11Texture2D *surf=NULL;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&surf))) return 0;
        resource=(ID3D11Resource *)surf;
    }
    float *data=malloc((size_t)m.w*m.h*16);
    if (!data) { FF_DROP(resource); return 0; }
    for (u32 j=0;j<n*(cube ? 6u : 1u);++j) {
        n_sub(o,o->d3d9.lod+j%n,j/n,&m);
        u32 bytes=m.pitch/m.w;
        for (u32 z=0;z<m.d;++z) {
            const u8 *src=images[j].pixels+z*n_slice(m);
            for (u32 i=0;i<m.w*m.h;++i) {
                u32 value=0;
                memcpy(&value,src+i*bytes,bytes);
                float *v=data+4*i;
                v[0]=snorm(value,m.format==61 ? 16 : 128);
                v[1]=m.format==61 ? snorm(value>>5,16) : snorm(value>>8,128);
                v[2]=m.format==61 ? (value>>10)/63.f : ((value>>16)&255)/255.f;
                v[3]=1;
            }
            D3D11_BOX box={0,0,z,m.w,m.h,z+1};
            ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx,resource,j,&box,data,m.w*16,m.w*m.h*16);
        }
    }
    free(data);
    ff_release(tex);
    HRESULT hr=ID3D11Device_CreateShaderResourceView(g_gfx.dev,resource,NULL,&tex->srv);
    FF_DROP(resource);
    if (FAILED(hr)) return 0;
    tex->levels=n;
    for (u32 i=0;i<n;++i) tex->generation[i]=m.generation;
    return 1;
}

/* Native DXGI layouts preserve signed normal maps and HDR values.
 * Avoid the legacy ARGB8 unpacker, including on 64-bit RGBA16F texels. */
DXGI_FORMAT n_color_format(u32 format)
{
    switch (format) {
    case 21: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case 22: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case 23: return DXGI_FORMAT_B5G6R5_UNORM;
    case 63: return DXGI_FORMAT_R8G8B8A8_SNORM;
    case 111: return DXGI_FORMAT_R16_FLOAT;
    case 112: return DXGI_FORMAT_R16G16_FLOAT;
    case 113: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case 114: return DXGI_FORMAT_R32_FLOAT;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

static int typed(WObject *o,FFTexture *tex,u32 n,u32 depth,int cube)
{
    D3D11_SUBRESOURCE_DATA levels[84];
    Image9 m;
    for (u32 i=0;i<n*(cube ? 6u : 1u);++i) {
        u32 p=n_sub(o,o->d3d9.lod+i%n,i/n,&m);
        levels[i]=(D3D11_SUBRESOURCE_DATA){w_ptr(p,n_slice(m)*m.d,0),m.pitch,n_slice(m)};
    }
    n_sub(o,o->d3d9.lod,0,&m);
    DXGI_FORMAT fmt=n_color_format(m.format);
    ID3D11Resource *resource;
    if (depth) {
        D3D11_TEXTURE3D_DESC d={m.w,m.h,depth,n,fmt,D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE,0,0};
        ID3D11Texture3D *volume=NULL;
        if (FAILED(ID3D11Device_CreateTexture3D(g_gfx.dev,&d,levels,&volume))) return 0;
        resource=(ID3D11Resource *)volume;
    } else {
        D3D11_TEXTURE2D_DESC d={m.w,m.h,n,cube ? 6u : 1u,fmt,{1,0},D3D11_USAGE_IMMUTABLE,
            D3D11_BIND_SHADER_RESOURCE,0,cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0};
        ID3D11Texture2D *image=NULL;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,levels,&image))) return 0;
        resource=(ID3D11Resource *)image;
    }
    ff_release(tex);
    HRESULT hr=ID3D11Device_CreateShaderResourceView(g_gfx.dev,resource,NULL,&tex->srv);
    FF_DROP(resource);
    if (FAILED(hr)) return 0;
    tex->levels=n;
    for (u32 i=0;i<n;++i) tex->generation[i]=m.generation;
    return 1;
}

int n_upload(WObject *o,FFTexture *texture,FFImage *images)
{
    Image9 s=o->d3d9;
    u32 lod=s.lod,n=s.levels-lod,bc=n_bc(s.format);
    u32 depth=o->type==N_VTEX ? s.d>>lod : 0;
    if (o->type==N_VTEX && !depth) depth=1;
    int cube=o->type==N_CUBE;
    u32 total=n*(cube ? 6u : 1u);
    if ((s.usage&(1|N_AUTOMIP)) && !n_resident_texture(o,texture)) return 0;
    int cached=texture->srv && texture->levels==n && texture->generation[0]==s.generation;
    Image9 top;
    n_sub(o,lod,0,&top);
    if (!cached && (s.format==63 || (s.format>=111 && s.format<=114))) {
        if (!typed(o,texture,n,depth,cube)) return 0;
        cached=1;
    }
    if (bc && !cached && !depth && !((top.w|top.h)&3)) cached=compressed(o,texture,bc,n,cube);
    if (cached && !g_scrub_pick_active) return 1;
    int ok=1;
    for (u32 j=0;j<total;++j) {
        Image9 m;
        u32 p=n_sub(o,lod+j%n,j/n,&m);
        if (!bc) images[j]=n_pixels(m,p,0);
        else {
            images[j]=(FFImage){.width=m.w,.height=m.h,.bits=32,.mask={0,0,0,0xff000000},.generation=s.generation};
            if (!cached && !n_expand(images+j,m,p,bc)) { total=j; ok=0; break; }
        }
    }
    /* RAM remains stale until LockRect/GetRenderTargetData. Do not
     * identify a resident render by the bytes from its last readback. */
    if (cached && (s.usage&1) && n_gpu_dirty(o)) images[0].pixels=NULL;
    if (ok && !cached) ok=s.format>=60 && s.format<=62 ? vectors(o,texture,images,n,depth,cube)
        : ff_upload_layers(texture,images,n,depth,cube);
    if (bc) {
        for (u32 j=0;j<total;++j) { free((void *)images[j].pixels); images[j].pixels=NULL; }
        /* The picker normally hashes linear pixels. Preserve the actual BC
         * payload identity without retaining a second expanded copy. */
        if (ok && g_scrub_pick_active && !texture->hash) {
            texture->hash=w_hash(2166136261u,w_ptr(o->data,o->bytes,0),o->bytes);
            if (!texture->hash) texture->hash=1;
        }
    }
    return ok;
}
