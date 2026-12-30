/* GPU StretchRect and ColorFill. Use the same pixel centres and integer
 * two-stage interpolation as the CPU capture path in dx9_target.c. */
#include "dx9.h"
#include "d3d_common/ff_dxbc.h"

static ID3D11VertexShader *triangle;
static ID3D11PixelShader *blit;
static ID3D11Buffer *params;
typedef struct { u32 src[4],dst[4],in_size[4],out_size[4],mode,color,pad[2]; } Params;

void n_blit_close(void)
{
    FF_DROP(triangle); FF_DROP(blit); FF_DROP(params);
}

static int setup(void)
{
    static const char vs[]=
        "float4 main(uint i:SV_VertexID):SV_Position{"
        "return float4(float2((i<<1)&2,i&2)*float2(2,-2)+float2(-1,1),0,1);}";
    static const char ps[]=
        "Texture2DArray<float4> src:register(t0);"
        "cbuffer P:register(b0){uint4 r,q,ins,outs;uint mode,color;};"
        "float4 raw(uint2 p){return src.Load(int4(p*ins.zw/ins.xy,0,0));}"
        "uint4 read4(uint2 p){uint2 t=p*ins.zw/ins.xy;"
        "return (uint4)(src.Load(int4(t,0,0))*255+.5);}"
        "uint4 blend4(uint4 a,uint4 b,uint f){return (a*(256-f)+b*f+128)>>8;}"
        "float4 main(float4 pos:SV_Position):SV_Target{"
        "uint2 d=(uint2)pos.xy*outs.xy/outs.zw;"
        "if(any(d<q.xy)||any(d>=q.zw)) discard;"
        "if(!mode)return ((color>>uint4(16,8,0,24))&255)/255.;"
        "uint2 m=((d-q.xy)*2+1)*(r.zw-r.xy)*128/(q.zw-q.xy);"
        "uint2 uv=min(max(m,128u)-128,(r.zw-r.xy-1)*256)+r.xy*256;"
        "if(mode==1)return read4((uv+128)>>8)/255.;"
        "uint2 p=uv>>8,f=uv&255,t=min(p+1,r.zw-1);"
        "if(mode==3)return raw((uv+128)>>8);"
        "if(mode==4)return lerp(lerp(raw(p),raw(uint2(t.x,p.y)),f.x/256.),"
        "lerp(raw(uint2(p.x,t.y)),raw(t),f.x/256.),f.y/256.);"
        "uint4 a=blend4(read4(p),read4(uint2(t.x,p.y)),f.x);"
        "uint4 b=blend4(read4(uint2(p.x,t.y)),read4(t),f.x);"
        "return blend4(a,b,f.y)/255.;}";
    if (params) return 1;
    ID3DBlob *v=NULL,*p=NULL;
    D3D11_BUFFER_DESC d={sizeof(Params),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    int ok=SUCCEEDED(ff_compile(vs,sizeof vs-1,"copy","main","vs_4_0",&v,NULL)) &&
        SUCCEEDED(ff_compile(ps,sizeof ps-1,"stretch","main","ps_5_0",&p,NULL)) &&
        SUCCEEDED(ID3D11Device_CreateVertexShader(g_gfx.dev,ID3D10Blob_GetBufferPointer(v),
            ID3D10Blob_GetBufferSize(v),NULL,&triangle)) &&
        SUCCEEDED(ID3D11Device_CreatePixelShader(g_gfx.dev,ID3D10Blob_GetBufferPointer(p),
            ID3D10Blob_GetBufferSize(p),NULL,&blit)) &&
        SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev,&d,NULL,&params));
    FF_DROP(v); FF_DROP(p);
    if (!ok) n_blit_close();
    return ok;
}

int n_blit(WObject *src,ID3D11ShaderResourceView *view,WObject *dst,
           ID3D11RenderTargetView *rt,const u32 *r,const u32 *q,u32 filter,u32 color)
{
    if (!setup()) return 0;
    ID3D11DeviceContext *c=g_gfx.ctx;
    u32 w=dst->d3d9.w,h=dst->d3d9.h;
    Params data={.mode=filter,.color=color,.out_size={w,h,w,h}};
    if (dst->va==nine.back) { data.out_size[2]=g_gfx.draw_w; data.out_size[3]=g_gfx.draw_h; }
    memcpy(data.src,r,16); memcpy(data.dst,q,16);
    ff_unbind();
    ID3D11DeviceContext_OMSetRenderTargets(c,0,NULL,NULL);
    if (src) {
        if (src->d3d9.format>26 || dst->d3d9.format>26) data.mode+=2;
        data.in_size[0]=data.in_size[2]=src->d3d9.w;
        data.in_size[1]=data.in_size[3]=src->d3d9.h;
        if (src->va==nine.back) {
            gfx_resolve();
            data.in_size[2]=g_gfx.frame_w; data.in_size[3]=g_gfx.frame_h;
        }
    }
    ID3D11DeviceContext_UpdateSubresource(c,(ID3D11Resource *)params,0,NULL,&data,0,0);
    D3D11_VIEWPORT v={0,0,(float)data.out_size[2],(float)data.out_size[3],0,1};
    ID3D11DeviceContext_RSSetState(c,NULL);
    ID3D11DeviceContext_RSSetViewports(c,1,&v);
    ID3D11DeviceContext_OMSetRenderTargets(c,1,&rt,NULL);
    ID3D11DeviceContext_OMSetBlendState(c,NULL,NULL,UINT32_MAX);
    ID3D11DeviceContext_OMSetDepthStencilState(c,NULL,0);
    ID3D11DeviceContext_IASetInputLayout(c,NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c,triangle,NULL,0);
    ID3D11DeviceContext_PSSetShader(c,blit,NULL,0);
    ID3D11DeviceContext_PSSetConstantBuffers(c,0,1,&params);
    ID3D11DeviceContext_PSSetShaderResources(c,0,1,&view);
    ID3D11DeviceContext_Draw(c,3,0);
    view=NULL;
    ID3D11DeviceContext_PSSetShaderResources(c,0,1,&view);
    return 1;
}
