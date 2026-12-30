#include "ffp.h"
#include <math.h>
#include <string.h>

void ff_defaults(FFState *s,u32 width,u32 height)
{
    memset(s,0,sizeof *s);
    for (u32 i=0;i<3;++i) for (u32 j=0;j<4;++j) s->matrix[i][5*j]=1;
    for (u32 i=0;i<8;++i) s->material[i]=1;
    s->vp[2]=width; s->vp[3]=height; s->max_z=1;
    s->rs[7]=s->rs[14]=s->rs[20]=s->rs[136]=s->rs[137]=s->rs[141]=1;
    s->rs[19]=2; s->rs[22]=3; s->rs[23]=4; s->rs[25]=8;
    s->rs[37]=s->rs[38]=0x3f800000u; s->rs[60]=UINT32_MAX;
    for (u32 i=0;i<8;++i) {
        u32 *t=s->stage[i];
        t[1]=i ? 1 : 4; t[2]=2; t[3]=1;
        t[4]=i ? 1 : 2; t[5]=2; t[6]=1; t[11]=i;
        t[12]=t[13]=t[14]=t[16]=t[17]=t[18]=1;
    }
}

/* Inverse transpose of the world linear part for row-vector normals. */
void ff_normal_matrix(const float *m,float out[16])
{
    memset(out,0,64);
    for (int i=0;i<3;++i) for (int j=0;j<3;++j) {
        int a=4*((i+1)%3),b=4*((i+2)%3),x=(j+1)%3,y=(j+2)%3;
        out[i*4+j]=m[a+x]*m[b+y]-m[a+y]*m[b+x];
    }
    float det=m[0]*out[0]+m[1]*out[1]+m[2]*out[2];
    if (det!=0) for (int i=0;i<12;++i) out[i]/=det;
}

enum { CACHE=64 };
#define TABLE(name,type) static struct { D3D11_##type##_DESC key; ID3D11##name##State *value; } name[CACHE]
TABLE(Rasterizer,RASTERIZER);
TABLE(DepthStencil,DEPTH_STENCIL);
TABLE(Blend,BLEND);
TABLE(Sampler,SAMPLER);

static u32 bucket(const void *p,size_t n)
{
    const u32 *words=p;
    u32 hash=2166136261u;
    for (n/=4;n--;) hash=(hash^*words++)*16777619u;
    return hash>>26;
}

#define FETCH(name,d,obj) do { \
    u32 i=bucket(&(d),sizeof(d)); \
    if (!name[i].value || memcmp(&name[i].key,&(d),sizeof(d))) { \
        FF_DROP(name[i].value); \
        if (FAILED(g_gfx.dev->lpVtbl->Create##name##State(g_gfx.dev,&(d),&name[i].value))) return 0; \
        name[i].key=(d); \
    } \
    obj=name[i].value; \
} while (0)

ID3D11SamplerState *ff_sampler(const D3D11_SAMPLER_DESC *desc)
{
    ID3D11SamplerState *ss;
    FETCH(Sampler,*desc,ss);
    return ss;
}

void ff_states_close(void)
{
    for (u32 i=0;i<CACHE;++i) {
        FF_DROP(Rasterizer[i].value); FF_DROP(DepthStencil[i].value);
        FF_DROP(Blend[i].value); FF_DROP(Sampler[i].value);
    }
}

/* Both D3D9 sampler banks use the same border conversion and LOD
 * restriction. MAXMIPLEVEL is the most detailed level allowed. */
void ff_sampler_limits(D3D11_SAMPLER_DESC *d,u32 color,u32 mip,u32 anisotropy,int anisotropic)
{
    for (u32 j=0;j<4;++j)
        d->BorderColor[j]=((color>>(j==3 ? 24 : 16-8*j))&255)/255.f;
    d->MinLOD=(float)(mip>14 ? 14 : mip);
    if (d->MaxLOD<d->MinLOD) d->MaxLOD=d->MinLOD;
    if (anisotropic) {
        d->Filter=D3D11_FILTER_ANISOTROPIC;
        d->MaxAnisotropy=!anisotropy ? 1 : anisotropy>16 ? 16 : anisotropy;
    }
}

static int bind_raster(const FFState *s)
{
    ID3D11DeviceContext *c=g_gfx.ctx;
    const u32 *r=s->rs;
    D3D11_RASTERIZER_DESC raster={0};
    raster.FillMode=D3D11_FILL_SOLID;
    raster.CullMode=(D3D11_CULL_MODE)r[22];
    raster.DepthClipEnable=!!r[136];
    raster.ScissorEnable=TRUE;
    if (s->depth_bits9) {
        float bias;
        memcpy(&bias,r+195,4);
        memcpy(&raster.SlopeScaledDepthBias,r+175,4);
        double scaled=(double)bias*(1u<<s->depth_bits9);
        raster.DepthBias=(int)round(fmax(-2147483648.,fmin(2147483647.,scaled)));
    } else raster.DepthBias=-(int)(r[47]&0xffff);
    ID3D11RasterizerState *rs;
    FETCH(Rasterizer,raster,rs);
    ID3D11DeviceContext_RSSetState(c,rs);
    return 1;
}

static int bind_depth(const FFState *s)
{
    ID3D11DeviceContext *c=g_gfx.ctx;
    const u32 *r=s->rs;
    D3D11_DEPTH_STENCIL_DESC depth={0};
    depth.DepthEnable=!!r[7];
    depth.DepthWriteMask=r[14] ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    depth.DepthFunc=(D3D11_COMPARISON_FUNC)r[23];
    if (s->depth_bits9 && r[52]) {
        depth.StencilEnable=TRUE;
        depth.StencilReadMask=(u8)r[58]; depth.StencilWriteMask=(u8)r[59];
        for (u32 face=0;face<2;++face) {
            D3D11_DEPTH_STENCILOP_DESC *op=face ? &depth.BackFace : &depth.FrontFace;
            const u32 *v=r+(face && r[185] ? 186 : 53);
            op->StencilFailOp=(D3D11_STENCIL_OP)v[0];
            op->StencilDepthFailOp=(D3D11_STENCIL_OP)v[1];
            op->StencilPassOp=(D3D11_STENCIL_OP)v[2];
            op->StencilFunc=(D3D11_COMPARISON_FUNC)v[3];
        }
    }
    ID3D11DepthStencilState *ds;
    FETCH(DepthStencil,depth,ds);
    ID3D11DeviceContext_OMSetDepthStencilState(c,ds,r[57]&255);
    return 1;
}

static int bind_blend(const FFState *s)
{
    ID3D11DeviceContext *c=g_gfx.ctx;
    const u32 *r=s->rs;
    D3D11_BLEND_DESC blend={0};
    D3D11_RENDER_TARGET_BLEND_DESC *b=blend.RenderTarget;
    b->BlendEnable=!!r[27];
    b->SrcBlend=(D3D11_BLEND)r[19]; b->DestBlend=(D3D11_BLEND)r[20];
    b->SrcBlendAlpha=D3D11_BLEND_ONE; b->DestBlendAlpha=D3D11_BLEND_ZERO;
    b->BlendOp=b->BlendOpAlpha=D3D11_BLEND_OP_ADD;
    b->RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    if (s->depth_bits9) {
        b->BlendOp=(D3D11_BLEND_OP)r[171];
        b->RenderTargetWriteMask=(u8)(r[168]&15);
        b->BlendOpAlpha=r[206] ? (D3D11_BLEND_OP)r[209] : b->BlendOp;
        /* The alpha factors cannot use D3D11's RGB-only enums. */
        static const u32 alpha[]={0,1,2,5,6,5,6,7,8,7,8,2};
        u32 src=r[206] ? r[207] : r[19],dst=r[206] ? r[208] : r[20];
        b->SrcBlendAlpha=(D3D11_BLEND)(src<12 ? alpha[src] : src);
        b->DestBlendAlpha=(D3D11_BLEND)(dst<12 ? alpha[dst] : dst);
        /* Do not mask or blend the independent D3D9 pick ID target. */
        blend.IndependentBlendEnable=TRUE;
        blend.RenderTarget[1].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    }
    ID3D11BlendState *bs;
    FETCH(Blend,blend,bs);
    float factor[4];
    for (u32 j=0;j<4;++j) factor[j]=((r[193]>>(j==3 ? 24 : 16-8*j))&255)/255.f;
    ID3D11DeviceContext_OMSetBlendState(c,bs,s->depth_bits9 ? factor : NULL,UINT32_MAX);
    return 1;
}

int ff_bind(const FFState *s,u32 dirty)
{
    if ((dirty&FF_RASTER) && !bind_raster(s)) return 0;
    if ((dirty&FF_DEPTH) && !bind_depth(s)) return 0;
    if ((dirty&FF_BLEND) && !bind_blend(s)) return 0;
    for (u32 k=0;k<(s->depth_bits9 ? 8u : 2u);++k) {
        if (!s->depth_bits9 && !(dirty&(FF_SAMPLER0<<k))) continue;
        const u32 *t=s->stage[k];
        D3D11_SAMPLER_DESC sampler={0};
        sampler.AddressU=(D3D11_TEXTURE_ADDRESS_MODE)t[13];
        sampler.AddressV=(D3D11_TEXTURE_ADDRESS_MODE)t[14];
        sampler.AddressW=s->depth_bits9 && t[25] ? (D3D11_TEXTURE_ADDRESS_MODE)t[25] : D3D11_TEXTURE_ADDRESS_WRAP;
        sampler.Filter=(D3D11_FILTER)((t[16]==2 ? 4 : 0)|(t[17]==2 ? 16 : 0)|(t[18]==3));
        sampler.MaxLOD=t[18]<=1 ? 0.f : 14.f;
        sampler.MaxAnisotropy=1; sampler.ComparisonFunc=D3D11_COMPARISON_NEVER;
        memcpy(&sampler.MipLODBias,t+19,4);
        if (s->depth_bits9) ff_sampler_limits(&sampler,t[15],t[20],t[21],t[16]==3 || t[17]==3);
        ID3D11SamplerState *ss=ff_sampler(&sampler);
        if (!ss) return 0;
        ID3D11DeviceContext_PSSetSamplers(g_gfx.ctx,k,1,&ss);
    }
    return 1;
}
