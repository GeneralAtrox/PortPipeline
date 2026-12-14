#include "n64_gbi.h"
#include "present.h"
#include "frame_capture.h"
#include "shader.h"

int msaa=1;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11VertexShader *vi_vs;
static ID3D11PixelShader *vi_ps;
static GfxTex scanout;
static ID3D11Buffer *indices;
static ID3D11Buffer *buf[2];
static ID3D11ShaderResourceView *srv[2];
static ID3D11DepthStencilState *depth[8];
static ID3D11BlendState *blend,*mask_only;
static ID3D11RasterizerState *raster,*raster_clamp;
static ID3D11DepthStencilView *zview;
static ID3D11RenderTargetView *rtv;
static ID3D11Texture2D *color;
static u32 width,height;
#define DROP(x) do { if (x) { IUnknown_Release((IUnknown *)(x)); (x)=NULL; } } while (0)
#define CHECK(x) do { if (FAILED(x)) port_exit(#x,1); } while (0)

void rdp_release(void) {
    DROP(indices); DROP(vs); DROP(ps); DROP(blend); DROP(mask_only); DROP(raster); DROP(raster_clamp);
    DROP(vi_vs); DROP(vi_ps); DROP(scanout.srv); DROP(scanout.tex);
    scanout.w=scanout.h=0;
    DROP(zview); DROP(rtv); DROP(color);
    for (int i=0;i<2;i++) { DROP(buf[i]); DROP(srv[i]); }
    for (int i=0;i<8;i++) DROP(depth[i]);
    width=height=0;
}
static void init(void) {
    ID3D11Device *dev=g_gfx.dev;
    if (!gfx_shaders(shader,"RDP",&vs,&ps)) port_exit("RDP shader",1);
    for (int i=0;i<2;i++) {
        D3D11_BUFFER_DESC d={0};
        d.ByteWidth=i?sizeof(frame.tex):sizeof(frame.v);
        d.StructureByteStride=i?4:sizeof(Vertex);
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        CHECK(ID3D11Device_CreateBuffer(dev,&d,NULL,&buf[i]));
        D3D11_SHADER_RESOURCE_VIEW_DESC sd={0};
        sd.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.NumElements=d.ByteWidth/d.StructureByteStride;
        CHECK(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource *)buf[i],&sd,&srv[i]));
    }
    static u32 ids[MAX_VERTS];
    for (u32 i=0;i<MAX_VERTS;i++) ids[i]=i;
    D3D11_BUFFER_DESC ib={0};
    ib.BindFlags=D3D11_BIND_INDEX_BUFFER;
    ib.ByteWidth=sizeof(ids);
    D3D11_SUBRESOURCE_DATA initial={ids,0,0};
    CHECK(ID3D11Device_CreateBuffer(dev,&ib,&initial,&indices));
    D3D11_RASTERIZER_DESC r={0};
    r.FillMode=D3D11_FILL_SOLID;
    r.CullMode=D3D11_CULL_NONE;
    r.DepthClipEnable=TRUE;
    r.ScissorEnable=TRUE;
    r.MultisampleEnable=TRUE;
    CHECK(ID3D11Device_CreateRasterizerState(dev,&r,&raster));
    r.DepthClipEnable=FALSE;
    CHECK(ID3D11Device_CreateRasterizerState(dev,&r,&raster_clamp));
    for (int i=0;i<8;i++) {
        D3D11_DEPTH_STENCIL_DESC d={0};
        d.DepthEnable=i!=0;
        d.DepthWriteMask=(i&2)?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;
        d.DepthFunc=(i&1)?D3D11_COMPARISON_LESS_EQUAL:D3D11_COMPARISON_ALWAYS;
        /* Emulate black writes to the Z image with a near-depth mask.
         * Compare the incoming interpolated Z before setting the bit. */
        d.StencilEnable=i!=0;
        d.StencilReadMask=d.StencilWriteMask=1;
        d.FrontFace.StencilFunc=(i&5)==1?D3D11_COMPARISON_EQUAL:D3D11_COMPARISON_ALWAYS;
        d.FrontFace.StencilFailOp=d.FrontFace.StencilDepthFailOp=D3D11_STENCIL_OP_KEEP;
        d.FrontFace.StencilPassOp=(i&4)?D3D11_STENCIL_OP_REPLACE:
                                  (i&2)?D3D11_STENCIL_OP_ZERO:D3D11_STENCIL_OP_KEEP;
        d.BackFace=d.FrontFace;
        CHECK(ID3D11Device_CreateDepthStencilState(dev,&d,&depth[i]));
    }
    D3D11_BLEND_DESC bd={0};
    D3D11_RENDER_TARGET_BLEND_DESC *b=&bd.RenderTarget[0];
    b->BlendEnable=TRUE;
    b->SrcBlend=D3D11_BLEND_SRC_ALPHA;
    b->DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    /* Source alpha controls coverage. The display surface stays opaque. */
    b->SrcBlendAlpha=D3D11_BLEND_ZERO;
    b->DestBlendAlpha=D3D11_BLEND_ONE;
    b->BlendOp=b->BlendOpAlpha=D3D11_BLEND_OP_ADD;
    b->RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED|D3D11_COLOR_WRITE_ENABLE_GREEN|D3D11_COLOR_WRITE_ENABLE_BLUE;
    CHECK(ID3D11Device_CreateBlendState(dev,&bd,&blend));
    b->RenderTargetWriteMask=0;
    CHECK(ID3D11Device_CreateBlendState(dev,&bd,&mask_only));
}
static void resize(void) {
    DROP(zview); DROP(rtv); DROP(color);
    D3D11_TEXTURE2D_DESC d={0};
    d.Width=width=g_gfx.draw_w;
    d.Height=height=g_gfx.draw_h;
    d.MipLevels=d.ArraySize=1;
    d.SampleDesc.Count=(UINT)msaa;
    d.Format=DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *z;
    CHECK(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&z));
    CHECK(ID3D11Device_CreateDepthStencilView(g_gfx.dev,(ID3D11Resource *)z,NULL,&zview));
    DROP(z);
    if (msaa>1) {
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags=D3D11_BIND_RENDER_TARGET;
        CHECK(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&color));
        CHECK(ID3D11Device_CreateRenderTargetView(g_gfx.dev,(ID3D11Resource *)color,NULL,&rtv));
    }
}
/* Gamma applies once to the completed framebuffer, after blending and
 * resolving. Use the deterministic VI curve without random dithering. */
static void vi_gamma(ID3D11DeviceContext *ctx) {
    static const char code[]=
        "Texture2D<float4> fb : register(t0);"
        "float4 vs_main(uint id:SV_VertexID):SV_POSITION {"
        " return float4(id==1?3:-1,id==2?3:-1,0,1); }"
        "float4 ps_main(float4 p:SV_POSITION):SV_TARGET {"
        " float3 c=round(fb.Load(int3(p.xy,0)).rgb*255);"
        " return float4(floor(sqrt(64*c))*(2.0/255),1); }";
    if (!vi_vs && !gfx_shaders(code,"VI",&vi_vs,&vi_ps)) port_exit("VI shader",1);
    u32 w=g_gfx.frame_w,h=g_gfx.frame_h;
    if (!gfx_tex_copy(&scanout,g_gfx.frame,w,h)) port_exit("VI framebuffer",1);
    D3D11_VIEWPORT vp={0,0,(float)w,(float)h,0,1};
    ID3D11DeviceContext_RSSetViewports(ctx,1,&vp);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&g_gfx.frame_rtv,NULL);
    ID3D11DeviceContext_OMSetBlendState(ctx,NULL,NULL,UINT32_MAX);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx,depth[0],0);
    ID3D11DeviceContext_VSSetShader(ctx,vi_vs,NULL,0);
    ID3D11DeviceContext_PSSetShader(ctx,vi_ps,NULL,0);
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&scanout.srv);
    ID3D11DeviceContext_Draw(ctx,3,0);
    ID3D11ShaderResourceView *none=NULL;
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&none);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);
}
void rdp_draw(Frame *f) {
    if (!vs) init();
    if (width!=g_gfx.draw_w || height!=g_gfx.draw_h) resize();
    ID3D11DeviceContext *ctx=g_gfx.ctx;
    ID3D11RenderTargetView *target=rtv?rtv:g_gfx.draw_rtv;
    D3D11_VIEWPORT vp={0,0,(float)width,(float)height,0,1};
    const float black[]={0,0,0,1};
    ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&target,zview);
    ID3D11DeviceContext_ClearDepthStencilView(ctx,zview,D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    ID3D11DeviceContext_ClearRenderTargetView(ctx,target,black);
    if (!f->count) return;
    D3D11_BOX box={0,0,0,f->count*sizeof(Vertex),1,1};
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)buf[0],0,&box,f->v,0,0);
    box.right=f->used*4;
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)buf[1],0,&box,f->tex,0,0);
    ID3D11DeviceContext_RSSetViewports(ctx,1,&vp);
    ID3D11DeviceContext_RSSetState(ctx,raster);
    ID3D11DeviceContext_IASetInputLayout(ctx,NULL);
    ID3D11DeviceContext_IASetIndexBuffer(ctx,indices,DXGI_FORMAT_R32_UINT,0);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(ctx,vs,NULL,0);
    ID3D11DeviceContext_PSSetShader(ctx,ps,NULL,0);
    ID3D11DeviceContext_VSSetShaderResources(ctx,0,1,srv);
    ID3D11DeviceContext_PSSetShaderResources(ctx,1,1,srv+1);
    for (u32 i=0,j;i<f->count;i=j) {
        u32 mode=f->v[i].mode&(19|DEPTH_MASK|DEPTH_CLAMP);
        const Scissor *s=f->clip+i/3;
        for (j=i+3;j<f->count && (f->v[j].mode&(19|DEPTH_MASK|DEPTH_CLAMP))==mode &&
             !memcmp(s,f->clip+j/3,sizeof(*s));j+=3) {}
        Scissor bounds=scissor_pixels(s,vp.Width,vp.Height);
        D3D11_RECT rect={(LONG)bounds.left,(LONG)bounds.top,(LONG)bounds.right,(LONG)bounds.bottom};
        if (rect.left>=rect.right || rect.top>=rect.bottom) continue;
        ID3D11DeviceContext_RSSetScissorRects(ctx,1,&rect);
        ID3D11DeviceContext_RSSetState(ctx,(mode&DEPTH_CLAMP)?raster_clamp:raster);
        u32 state=(mode&3)|((mode&DEPTH_MASK)?4:0);
        ID3D11DeviceContext_OMSetDepthStencilState(ctx,depth[state],(state&4)?1:0);
        ID3D11DeviceContext_OMSetBlendState(ctx,(mode&DEPTH_MASK)?mask_only:(mode&16)?blend:NULL,NULL,UINT32_MAX);
        ID3D11DeviceContext_DrawIndexed(ctx,j-i,i,0);
        if (g_fcap_on) fcap_rec("\"k\":\"draw\",\"prim\":%u,\"mode\":%u",(j-i)/3,mode);
    }
    D3D11_RECT full={0,0,(LONG)g_gfx.frame_w,(LONG)g_gfx.frame_h};
    ID3D11DeviceContext_RSSetScissorRects(ctx,1,&full);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);
    if (color) ID3D11DeviceContext_ResolveSubresource(ctx,(ID3D11Resource *)g_gfx.draw,0,
        (ID3D11Resource *)color,0,DXGI_FORMAT_R8G8B8A8_UNORM);
    gfx_resolve();
    if (m.vi_reg[0]&VI_GAMMA) vi_gamma(ctx);
}
