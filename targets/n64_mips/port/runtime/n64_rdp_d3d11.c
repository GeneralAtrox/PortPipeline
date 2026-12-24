#include "n64_gbi.h"
#include "present.h"
#include "frame_capture.h"
#include "shader.h"
#include "scene_radar.h"
#include "wide_check.h"
#include <d3d11_1.h>

int msaa=1;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11VertexShader *vi_vs;
static ID3D11PixelShader *vi_ps;
static ID3D11Buffer *vi_cb;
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
/* The RDP keeps what a list does not redraw. Pokemon Stadium draws a menu's
 * frame once into each of its framebuffers, then only the parts that change,
 * so each guest buffer keeps its own copy of the host target. */
extern int between;
static struct { u32 image,used; ID3D11Texture2D *tex; } kept[3];
static u32 clock_used;
#define DROP(x) do { if (x) { IUnknown_Release((IUnknown *)(x)); (x)=NULL; } } while (0)
#define CHECK(x) do { if (FAILED(x)) port_exit(#x,1); } while (0)

void rdp_release(void) {
    DROP(indices); DROP(vs); DROP(ps); DROP(blend); DROP(mask_only); DROP(raster); DROP(raster_clamp);
    DROP(vi_vs); DROP(vi_ps); DROP(vi_cb); DROP(scanout.srv); DROP(scanout.tex);
    scanout.w=scanout.h=0;
    DROP(zview); DROP(rtv); DROP(color);
    for (int i=0;i<2;i++) { DROP(buf[i]); DROP(srv[i]); }
    for (int i=0;i<8;i++) DROP(depth[i]);
    for (int i=0;i<3;i++) { DROP(kept[i].tex); kept[i].image=0; }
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
    for (int i=0;i<3;i++) { DROP(kept[i].tex); kept[i].image=0; }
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
/* The VI shows the framebuffer in the window H_VIDEO and V_VIDEO describe,
 * stepping it by X_SCALE and Y_SCALE (Banjo-Kazooie's 292x216 sits inside a
 * black border). Only an NTSC window that is clearly inset moves the picture,
 * at the original shape. dst is that window as a fraction of the screen, src
 * the part of the rendered frame it shows. */
static int vi_window(float dst[4],float src[2]) {
    u32 h=m.vi_reg[9],v=m.vi_reg[10];
    int x0=(int)(h>>16&1023),x1=(int)(h&1023),y0=(int)(v>>16&1023),y1=(int)(v&1023);
    float xs=(float)(m.vi_reg[12]&4095)/1024,ys=(float)(m.vi_reg[13]&4095)/1024;
    u32 fb=m.vi_reg[2]&4095;
    dst[0]=dst[1]=0; dst[2]=dst[3]=src[0]=src[1]=1;
    if (wide!=1 || tall!=1 || !fb || fb>320 || xs<=0 || ys<=0 || ys>1.01f) return 0;
    if (x0<108 || x1>748 || y0<35 || y1>511 || x1<=x0 || y1<=y0) return 0;
    if (x0<=112 && x1>=744 && y0<=41 && y1>=505) return 0;
    dst[0]=(float)(x0-108)/640; dst[2]=(float)(x1-x0)/640;
    dst[1]=(float)(y0-37)/480;  dst[3]=(float)(y1-y0)/480;
    /* image_scale() put the framebuffer width across the whole target. */
    src[0]=fminf(1,(float)(x1-x0)*xs/(float)fb);
    src[1]=fminf(1,(float)(y1-y0)/2*ys/(ys*240));
    return 1;
}
/* Window placement and gamma apply once to the completed framebuffer, after
 * blending and resolving. Use the deterministic VI curve without random
 * dithering. */
static void vi_scanout(ID3D11DeviceContext *ctx) {
    static const char code[]=
        "Texture2D<float4> fb : register(t0);"
        "cbuffer Vi : register(b0) { float4 dst; float4 src; };"
        "float4 vs_main(uint id:SV_VertexID):SV_POSITION {"
        " return float4(id==1?3:-1,id==2?3:-1,0,1); }"
        "float4 ps_main(float4 p:SV_POSITION):SV_TARGET {"
        " float2 q=(p.xy-dst.xy)/dst.zw;"
        " if (any(q<0) || any(q>=1)) return float4(0,0,0,1);"
        " float3 c=round(fb.Load(int3(q*src.xy,0)).rgb*255);"
        " if (src.z>0) c=floor(sqrt(64*c))*2;"
        " return float4(c/255,1); }";
    float to[4],from[2];
    int gamma=(m.vi_reg[0]&VI_GAMMA)!=0,inset=vi_window(to,from);
    if (!gamma && !inset) return;
    if (!vi_vs && !gfx_shaders(code,"VI",&vi_vs,&vi_ps)) port_exit("VI shader",1);
    if (!vi_cb) {
        D3D11_BUFFER_DESC d={0};
        d.ByteWidth=32; d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        CHECK(ID3D11Device_CreateBuffer(g_gfx.dev,&d,NULL,&vi_cb));
    }
    u32 w=g_gfx.frame_w,h=g_gfx.frame_h;
    float values[8]={to[0]*(float)w,to[1]*(float)h,to[2]*(float)w,to[3]*(float)h,
                     from[0]*(float)w,from[1]*(float)h,(float)gamma,0};
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)vi_cb,0,NULL,values,0,0);
    if (!gfx_tex_copy(&scanout,g_gfx.frame,w,h)) port_exit("VI framebuffer",1);
    D3D11_VIEWPORT vp={0,0,(float)w,(float)h,0,1};
    ID3D11DeviceContext_RSSetViewports(ctx,1,&vp);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&g_gfx.frame_rtv,NULL);
    ID3D11DeviceContext_OMSetBlendState(ctx,NULL,NULL,UINT32_MAX);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx,depth[0],0);
    ID3D11DeviceContext_VSSetShader(ctx,vi_vs,NULL,0);
    ID3D11DeviceContext_PSSetShader(ctx,vi_ps,NULL,0);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx,0,1,&vi_cb);
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&scanout.srv);
    ID3D11DeviceContext_Draw(ctx,3,0);
    ID3D11ShaderResourceView *none=NULL;
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&none);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);
}
/* A single state batch can contain the room and several unrelated models.
 * Split on texture or a jump outside a 32-vertex source neighbourhood.
 * Zero source denotes screen-space geometry. Preserve clip W as depth. */
static void radar_batch(const Frame *f,u32 i,u32 end,const Scissor *s) {
    RadarView view={160,120,120/wide,-120/tall,320*s->left,240*s->top,320*s->right,240*s->bottom};
    while (i<end) {
        u32 key=f->source[i], j=i+3;
        if (!key) { i=j; continue; }
        while (j<end && f->source[j] && f->v[j].base==f->v[i].base &&
               f->source[j]+512>key && f->source[j]<key+512) j+=3;
        float p[RADAR_SAMPLES][3];
        u32 count=j-i, n=count<RADAR_SAMPLES?count:RADAR_SAMPLES;
        for (u32 k=0;k<n;k++) {
            const float *v=f->v[i+scene_radar_index(k,count)].p;
            p[k][0]=v[0]*wide*(4.0f/3.0f);
            p[k][1]=v[1]*tall;
            p[k][2]=v[3];
        }
        scene_radar_project(key,p,n,view);
        i=j;
    }
}

static ID3D11Texture2D *surface(void) { return color?color:g_gfx.draw; }
/* Returns nonzero when this buffer's previous picture is back in the target. */
static int restore(ID3D11DeviceContext *ctx,u32 image) {
    for (int i=0;image && i<3;i++) if (kept[i].image==image) {
        kept[i].used=++clock_used;
        ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)surface(),(ID3D11Resource *)kept[i].tex);
        return 1;
    }
    return 0;
}
static int image_kept(u32 image) {
    for (int i=0;image && i<3;i++) if (kept[i].image==image) return 1;
    return 0;
}
/* A kept picture must not carry last frame's pixels into widened margins:
 * whatever the game does not paint there again stays black. */
static void clear_margins(ID3D11DeviceContext *ctx,ID3D11RenderTargetView *target) {
    ID3D11DeviceContext1 *one;
    if (wide<=1 && tall<=1) return;
    if (FAILED(ID3D11DeviceContext_QueryInterface(ctx,&IID_ID3D11DeviceContext1,(void **)&one))) return;
    LONG w=(LONG)width,h=(LONG)height;
    LONG x=(LONG)((float)w*(1-1/fmaxf(wide,1))/2),y=(LONG)((float)h*(1-1/fmaxf(tall,1))/2);
    D3D11_RECT r[4]={{0,0,x,h},{w-x,0,w,h},{0,0,w,y},{0,h-y,w,h}};
    ID3D11DeviceContext1_ClearView(one,(ID3D11View *)target,wide_check_clear_rgba(),r,4);
    ID3D11DeviceContext1_Release(one);
}
static void keep(ID3D11DeviceContext *ctx,u32 image) {
    if (!image || between) return;
    int slot=0;
    for (int i=0;i<3;i++) {
        if (kept[i].image==image) { slot=i; break; }
        if (kept[i].used<kept[slot].used) slot=i;
    }
    if (!kept[slot].tex) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(surface(),&d);
        CHECK(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&kept[slot].tex));
    }
    kept[slot].image=image; kept[slot].used=++clock_used;
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)kept[slot].tex,(ID3D11Resource *)surface());
}
void rdp_draw(Frame *f) {
    if (!vs) init();
    if (width!=g_gfx.draw_w || height!=g_gfx.draw_h) resize();
    ID3D11DeviceContext *ctx=g_gfx.ctx;
    ID3D11RenderTargetView *target=rtv?rtv:g_gfx.draw_rtv;
    D3D11_VIEWPORT vp={0,0,(float)width,(float)height,0,1};
    ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&target,zview);
    ID3D11DeviceContext_ClearDepthStencilView(ctx,zview,D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
    if (!restore(ctx,f->image)) ID3D11DeviceContext_ClearRenderTargetView(ctx,target,wide_check_clear_rgba());
    else clear_margins(ctx,target);
    if (g_fcap_on) fcap_begin(f,image_kept(f->image));
    if (!f->count) { if (g_fcap_on) fcap_present(); return; }
    if (g_wide_check) n64_wide_check(f);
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
        if (scene_radar_active && !(mode&DEPTH_MASK)) radar_batch(f,i,j,s);
        if (g_fcap_on) fcap_draw(f,i,j,mode,&rect);
    }
    keep(ctx,f->image);
    D3D11_RECT full={0,0,(LONG)g_gfx.frame_w,(LONG)g_gfx.frame_h};
    ID3D11DeviceContext_RSSetScissorRects(ctx,1,&full);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);
    if (color) ID3D11DeviceContext_ResolveSubresource(ctx,(ID3D11Resource *)g_gfx.draw,0,
        (ID3D11Resource *)color,0,DXGI_FORMAT_R8G8B8A8_UNORM);
    gfx_resolve();
    vi_scanout(ctx);
    if (g_fcap_on) fcap_present();
}
