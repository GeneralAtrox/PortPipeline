/* Freestanding input PE. Only its translated code runs. */
#define COBJMACROS
#include <d3d11_1.h>
#include <dxgi1_5.h>
#include <d3dcompiler.h>
int _fltused;
#define CHECK(x) do { if(FAILED(x)) return __LINE__; } while(0)
#define VERIFY(x) do { if(!(x)) return __LINE__; } while(0)
static const char vs_src[]=
    "cbuffer Data { float4 color; float4 z; };"
    "struct V { float4 p:SV_Position; float2 uv:TEXCOORD; };"
    "V main(float4 v:POSITION) { V o; o.uv=v.zw; o.p=float4(v.xy,z.x,1); return o; }";
static const char ps_src[]=
    "Texture2D tex; SamplerState samp; cbuffer Data { float4 color; float4 z; };"
    "float4 main(float4 p:SV_Position, float2 uv:TEXCOORD):SV_Target { return color.a==0?tex.Sample(samp,uv):color; }";
static const float verts[24]={
    -1,1,0,0, 1,1,1,0, -1,-1,0,1, -1,-1,0,1, 1,1,1,0, 1,-1,1,1
};
static const WORD indices[]={0,1,2,3,4,5};
static const UINT pixels[]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff};
static const float clear[]={1,0,1,1};
static const float base[]={0,0,0,0,0.5f,0,0,0};
static const float behind[]={1,0,1,1,0.875f,0,0,0};
static const float overlay[]={0,0,0,128.0f/255.0f,0.25f,0,0,0};
static const D3D11_INPUT_ELEMENT_DESC input={"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,0,0};
static const D3D11_BUFFER_DESC vb_desc={96,D3D11_USAGE_DYNAMIC,D3D11_BIND_VERTEX_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
#ifdef PREFLIGHT
static const D3D11_BUFFER_DESC ib_desc={12,D3D11_USAGE_DYNAMIC,D3D11_BIND_INDEX_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
#else
static const D3D11_BUFFER_DESC ib_desc={12,D3D11_USAGE_IMMUTABLE,D3D11_BIND_INDEX_BUFFER,0,0,0};
#endif
#ifdef PREFLIGHT
#include "w64_preflight.h"
static const D3D11_BUFFER_DESC cb_desc={32,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
#else
static const D3D11_BUFFER_DESC cb_desc={32,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
#endif
static const D3D11_SUBRESOURCE_DATA ix={indices,0,0},texels={pixels,8,16};
static const D3D11_TEXTURE2D_DESC tex_desc={2,2,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
    D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE,0,0};
static const D3D11_TEXTURE2D_DESC read_desc={32,24,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
    D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
static const D3D11_TEXTURE2D_DESC z_desc={32,24,1,1,DXGI_FORMAT_D32_FLOAT,{1,0},
    D3D11_USAGE_DEFAULT,D3D11_BIND_DEPTH_STENCIL,0,0};
static const DXGI_SWAP_CHAIN_DESC1 swap={32,24,DXGI_FORMAT_R8G8B8A8_UNORM,FALSE,
    {1,0},DXGI_USAGE_RENDER_TARGET_OUTPUT,2,DXGI_SCALING_STRETCH,DXGI_SWAP_EFFECT_FLIP_DISCARD,0,0};
static D3D11_RASTERIZER_DESC rs;
static D3D11_SAMPLER_DESC ss;
static D3D11_DEPTH_STENCIL_DESC ds;
static D3D11_BLEND_DESC bs;
static DXGI_ADAPTER_DESC1 ad;
static DXGI_OUTPUT_DESC display;
static const D3D11_VIEWPORT vp={0,0,32,24,0,1};
static const RECT all={0,0,32,24},left={0,0,8,24};
static const D3D11_QUERY_DESC query_desc={D3D11_QUERY_OCCLUSION,0};
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static ID3D11Buffer *vb,*ib,*cb;
static ID3D11RenderTargetView *rt;
static ID3D11DepthStencilView *depth;
static ID3D11ShaderResourceView *srv;
static ID3D11SamplerState *sampler;
static ID3D11BlendState *blend;
static IDXGISwapChain1 *chain;

static int fill(void)
{
    D3D11_MAPPED_SUBRESOURCE map;
#ifdef PREFLIGHT
    CHECK(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)ib,0,D3D11_MAP_WRITE_DISCARD,0,&map));
    for(UINT i=0;i<6;i++) ((volatile WORD *)map.pData)[i]=indices[i];
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)ib,0);
#endif
    CHECK(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)vb,0,D3D11_MAP_WRITE_DISCARD,0,&map));
    VERIFY((UINT64)map.pData>=0x40000000000ull && (UINT64)map.pData<0x40030000000ull);
    for(UINT i=0;i<24;i++) ((volatile float *)map.pData)[i]=verts[i];
    return 0;
}
static int constants(const float *values)
{
#ifdef PREFLIGHT
    D3D11_MAPPED_SUBRESOURCE map;
    CHECK(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)cb,0,D3D11_MAP_WRITE_DISCARD,0,&map));
    for(UINT i=0;i<8;i++) ((volatile float *)map.pData)[i]=values[i];
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)cb,0);
#else
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)cb,0,NULL,values,0,0);
#endif
    return 0;
}
static int draw(void)
{
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)vb,0);
    ID3D11DeviceContext_ClearRenderTargetView(ctx,rt,clear);
    ID3D11DeviceContext_ClearDepthStencilView(ctx,depth,D3D11_CLEAR_DEPTH,1.0f,0);
    ID3D11DeviceContext_RSSetScissorRects(ctx,1,&all);
    ID3D11DeviceContext_OMSetBlendState(ctx,NULL,NULL,~0u);
    VERIFY(!constants(base));
    ID3D11DeviceContext_DrawIndexed(ctx,6,0,0);
    VERIFY(!constants(behind));
    ID3D11DeviceContext_Draw(ctx,6,0);
    ID3D11DeviceContext_RSSetScissorRects(ctx,1,&left);
    ID3D11DeviceContext_OMSetBlendState(ctx,blend,NULL,~0u);
    VERIFY(!constants(overlay));
    ID3D11DeviceContext_DrawInstanced(ctx,6,1,0,0);
    ID3D11DeviceContext_DrawIndexedInstanced(ctx,6,1,0,0,0);
    return 0;
}
static int compute(void)
{
    static const char cs_src[]="RWBuffer<uint> dst; [numthreads(4,1,1)]"
        "void main(uint3 i:SV_DispatchThreadID) { dst[i.x]=123+i.x; }";
    static const D3D11_BUFFER_DESC output={16,D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS,0,0,0};
    static const D3D11_BUFFER_DESC read={16,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
    static D3D11_UNORDERED_ACCESS_VIEW_DESC view;
    view.Format=DXGI_FORMAT_R32_UINT;view.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;view.Buffer.NumElements=4;
    ID3D11Buffer *out,*data;
    ID3D11ComputeShader *cs;
    ID3D11UnorderedAccessView *uav;
    ID3DBlob *code;
    CHECK(D3DCompile(cs_src,sizeof cs_src-1,NULL,NULL,NULL,"main","cs_5_0",0,0,&code,NULL));
    CHECK(ID3D11Device_CreateComputeShader(dev,ID3D10Blob_GetBufferPointer(code),
          ID3D10Blob_GetBufferSize(code),NULL,&cs));
    CHECK(ID3D11Device_CreateBuffer(dev,&output,NULL,&out));
    CHECK(ID3D11Device_CreateBuffer(dev,&read,NULL,&data));
    CHECK(ID3D11Device_CreateUnorderedAccessView(dev,(ID3D11Resource *)out,&view,&uav));
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx,0,1,&uav,NULL);
    ID3D11DeviceContext_CSSetShader(ctx,cs,NULL,0);
    ID3D11DeviceContext_Dispatch(ctx,1,1,1);
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)data,(ID3D11Resource *)out);
    D3D11_MAPPED_SUBRESOURCE map;
    CHECK(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)data,0,D3D11_MAP_READ,0,&map));
    for(UINT i=0;i<4;i++) VERIFY(((UINT *)map.pData)[i]==123+i);
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)data,0);
    return 0;
}
int entry(void)
{
#ifdef PREFLIGHT
    int error=services();
    if(!error) error=files();
    if(!error) error=input_test();
    if(!error) error=sound();
    if(error) return error;
#endif
    IDXGIFactory2 *factory;
    IDXGIAdapter1 *adapter;
    IDXGIOutput *output;
    CHECK(CreateDXGIFactory1(&IID_IDXGIFactory2,(void **)&factory));
    CHECK(IDXGIFactory2_EnumAdapters1(factory,0,&adapter));
    CHECK(IDXGIAdapter1_GetDesc1(adapter,&ad));
    CHECK(IDXGIAdapter1_EnumOutputs(adapter,0,&output));
    CHECK(IDXGIOutput_GetDesc(output,&display));
    UINT modes;
    CHECK(IDXGIOutput_GetDisplayModeList(output,DXGI_FORMAT_R8G8B8A8_UNORM,0,&modes,NULL));
    VERIFY(modes>0);
    static const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_10_1};
    D3D_FEATURE_LEVEL actual;
    CHECK(IDXGIFactory2_MakeWindowAssociation(factory,(HWND)1,DXGI_MWA_NO_ALT_ENTER));
    CHECK(D3D11CreateDevice((IDXGIAdapter *)adapter,D3D_DRIVER_TYPE_UNKNOWN,NULL,0,levels,2,7,&dev,&actual,&ctx));
    VERIFY(actual==levels[0] && ID3D11Device_GetFeatureLevel(dev)==actual);
    D3D11_FEATURE_DATA_THREADING threading;
    CHECK(ID3D11Device_CheckFeatureSupport(dev,D3D11_FEATURE_THREADING,&threading,sizeof threading));
    IDXGIDevice1 *dx;
    CHECK(ID3D11Device_QueryInterface(dev,&IID_IDXGIDevice1,(void **)&dx));
    IDXGIAdapter *same;
    CHECK(IDXGIDevice1_GetAdapter(dx,&same));
    VERIFY(same==(IDXGIAdapter *)adapter);
    IDXGIFactory5 *parent;
    CHECK(IDXGIAdapter_GetParent(same,&IID_IDXGIFactory5,(void **)&parent));
    BOOL tearing=TRUE;
    CHECK(IDXGIFactory5_CheckFeatureSupport(parent,DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof tearing));
    VERIFY(!tearing);
    UINT latency;
    INT priority;
    CHECK(IDXGIDevice1_GetMaximumFrameLatency(dx,&latency));
    CHECK(IDXGIDevice1_GetGPUThreadPriority(dx,&priority));
    VERIFY(priority==0 && latency==3);
    CHECK(IDXGIDevice1_SetMaximumFrameLatency(dx,1));
    CHECK(IDXGIDevice1_GetMaximumFrameLatency(dx,&latency));
    VERIFY(latency==1);
    ID3D11DeviceContext1 *ctx1;
    CHECK(ID3D11DeviceContext_QueryInterface(ctx,&IID_ID3D11DeviceContext1,(void **)&ctx1));
    CHECK(IDXGIFactory2_CreateSwapChainForHwnd(factory,(IUnknown *)dev,(HWND)1,&swap,NULL,NULL,&chain));
    ID3D11Texture2D *back,*tex,*z;
    CHECK(IDXGISwapChain1_GetBuffer(chain,0,&IID_ID3D11Texture2D,(void **)&back));
    CHECK(ID3D11Device_CreateRenderTargetView(dev,(ID3D11Resource *)back,NULL,&rt));
    /* Two 2x2 slices stored side by side in a 4x2 colour strip. The
       forced WARP resample checks both shadows against the actual GPU. */
    static const D3D11_TEXTURE3D_DESC cube={2,2,2,1,DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
    static const UINT strip[]={1,2,3,4,5,6,7,8},replacement[]={9,10,11,12,13,14,15,16};
    static const D3D11_SUBRESOURCE_DATA slices={strip,16,8};
    ID3D11Texture3D *initial,*updated;
    CHECK(ID3D11Device_CreateTexture3D(dev,&cube,&slices,&initial));
    CHECK(ID3D11Device_CreateTexture3D(dev,&cube,NULL,&updated));
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)updated,0,NULL,replacement,16,8);
    CHECK(ID3D11Device_CreateTexture2D(dev,&tex_desc,&texels,&tex));
    CHECK(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource *)tex,NULL,&srv));
    ID3D11Texture2D_Release(tex);
    CHECK(ID3D11Device_CreateTexture2D(dev,&z_desc,NULL,&z));
    CHECK(ID3D11Device_CreateDepthStencilView(dev,(ID3D11Resource *)z,NULL,&depth));
    ID3DBlob *vsb,*psb;
    CHECK(D3DCompile(vs_src,sizeof vs_src-1,NULL,NULL,NULL,"main","vs_5_0",0,0,&vsb,NULL));
    CHECK(D3DCompile(ps_src,sizeof ps_src-1,NULL,NULL,NULL,"main","ps_5_0",0,0,&psb,NULL));
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11InputLayout *layout;
#define CODE(x) ID3D10Blob_GetBufferPointer(x),ID3D10Blob_GetBufferSize(x)
    CHECK(dev->lpVtbl->CreateVertexShader(dev,CODE(vsb),NULL,&vs));
    CHECK(dev->lpVtbl->CreatePixelShader(dev,CODE(psb),NULL,&ps));
    CHECK(dev->lpVtbl->CreateInputLayout(dev,&input,1,CODE(vsb),&layout));
    ID3D10Blob_Release(vsb);ID3D10Blob_Release(psb);
    CHECK(ID3D11Device_CreateBuffer(dev,&vb_desc,NULL,&vb));
    CHECK(ID3D11Device_CreateBuffer(dev,&ib_desc,&ix,&ib));
    CHECK(ID3D11Device_CreateBuffer(dev,&cb_desc,NULL,&cb));
    ID3D11RasterizerState *raster;
    ID3D11DepthStencilState *stencil;
    rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_NONE;rs.ScissorEnable=TRUE;rs.DepthClipEnable=TRUE;
    CHECK(ID3D11Device_CreateRasterizerState(dev,&rs,&raster));
    ss.AddressU=ss.AddressV=ss.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    ss.ComparisonFunc=D3D11_COMPARISON_NEVER;ss.MaxAnisotropy=1;
    CHECK(ID3D11Device_CreateSamplerState(dev,&ss,&sampler));
    ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_LESS;
    CHECK(ID3D11Device_CreateDepthStencilState(dev,&ds,&stencil));
    D3D11_RENDER_TARGET_BLEND_DESC *t=&bs.RenderTarget[0];
    t->BlendEnable=TRUE;t->SrcBlend=D3D11_BLEND_SRC_ALPHA;t->DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    t->SrcBlendAlpha=D3D11_BLEND_ZERO;t->DestBlendAlpha=D3D11_BLEND_ONE;
    t->BlendOp=t->BlendOpAlpha=D3D11_BLEND_OP_ADD;t->RenderTargetWriteMask=15;
    CHECK(ID3D11Device_CreateBlendState(dev,&bs,&blend));
    ID3D11DeviceContext_RSSetViewports(ctx,1,&vp);
    ID3D11DeviceContext_RSSetState(ctx,raster);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&rt,depth);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx,stencil,0);
    ID3D11DeviceContext_IASetInputLayout(ctx,layout);
    UINT stride=16,offset=0;
    ID3D11DeviceContext_IASetVertexBuffers(ctx,0,1,&vb,&stride,&offset);
    ID3D11DeviceContext_IASetIndexBuffer(ctx,ib,DXGI_FORMAT_R16_UINT,0);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(ctx,vs,NULL,0);
    ID3D11DeviceContext_PSSetShader(ctx,ps,NULL,0);
    ID3D11DeviceContext1_VSSetConstantBuffers1(ctx1,0,1,&cb,NULL,NULL);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx,0,1,&cb);
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&srv);
    ID3D11DeviceContext_PSSetSamplers(ctx,0,1,&sampler);
    ID3D11VertexShader_Release(vs);ID3D11PixelShader_Release(ps);
    VERIFY(!fill());VERIFY(!draw());
    VERIFY(!fill()); /* F6 while a guest mapping is outstanding. */
    CHECK(IDXGISwapChain1_Present(chain,0,0));
#ifdef PREFLIGHT
    error=stream();
    if(error) return error;
    static const D3D11_TEXTURE2D_DESC array_desc={2,2,0,2,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
        D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,0,D3D11_RESOURCE_MISC_GENERATE_MIPS};
    static const D3D11_TEXTURE2D_DESC tiny_desc={1,1,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
        D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
    ID3D11Texture2D *array,*tiny;
    ID3D11ShaderResourceView *view;
    CHECK(ID3D11Device_CreateTexture2D(dev,&array_desc,NULL,&array));
    CHECK(ID3D11Device_CreateTexture2D(dev,&tiny_desc,NULL,&tiny));
    CHECK(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource *)array,NULL,&view));
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)array,2,NULL,pixels,8,16);
    ID3D11DeviceContext_GenerateMips(ctx,view);
    ID3D11DeviceContext_CopySubresourceRegion(ctx,(ID3D11Resource *)tiny,0,0,0,0,(ID3D11Resource *)array,3,NULL);
    D3D11_MAPPED_SUBRESOURCE mip;
    CHECK(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)tiny,0,D3D11_MAP_READ,0,&mip));
    VERIFY(*(UINT *)mip.pData==0xff808080);
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)tiny,0);
#endif
    ID3D11Query *query;
    CHECK(ID3D11Device_CreateQuery(dev,&query_desc,&query));
    ID3D11DeviceContext_Begin(ctx,(ID3D11Asynchronous *)query);
    VERIFY(!draw());
    ID3D11DeviceContext_End(ctx,(ID3D11Asynchronous *)query);
    ID3D11Texture2D *staging;
    CHECK(ID3D11Device_CreateTexture2D(dev,&read_desc,NULL,&staging));
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)staging,(ID3D11Resource *)back);
    static const D3D11_BOX area={16,12,0,17,13,1};
    ID3D11DeviceContext_CopySubresourceRegion(ctx,(ID3D11Resource *)staging,0,0,0,0,
                                             (ID3D11Resource *)back,0,&area);
    D3D11_MAPPED_SUBRESOURCE readback;
    CHECK(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)staging,0,D3D11_MAP_READ,0,&readback));
    VERIFY(readback.RowPitch==128 && *(UINT *)readback.pData==0xffffffff);
    VERIFY(((UINT *)readback.pData)[32]==0xff00007f && ((UINT *)readback.pData)[16]==0xff00ff00);
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)staging,0);
    ID3D11Texture2D_Release(staging);
    ID3D11DeviceContext_Flush(ctx);
    UINT64 done=0;
    while(ID3D11DeviceContext_GetData(ctx,(ID3D11Asynchronous *)query,&done,sizeof done,0)==S_FALSE){}
    VERIFY(done==32*24+8*24);
    VERIFY(!compute());
    CHECK(IDXGISwapChain1_Present1(chain,0,0,NULL));
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11DeviceContext_ClearRenderTargetView(ctx,rt,clear);
    CHECK(IDXGISwapChain1_Present(chain,0,0));
    ID3D11RenderTargetView_Release(rt);ID3D11Texture2D_Release(back);
    CHECK(IDXGISwapChain1_ResizeBuffers(chain,2,16,8,DXGI_FORMAT_B8G8R8A8_UNORM,0));
    DXGI_SWAP_CHAIN_DESC1 resized;
    CHECK(IDXGISwapChain1_GetDesc1(chain,&resized));
    VERIFY(resized.Width==16 && resized.Height==8 && resized.Format==DXGI_FORMAT_B8G8R8A8_UNORM);
    IDXGISwapChain1_Release(chain);
    static DXGI_SWAP_CHAIN_DESC legacy;
    legacy.BufferDesc.Width=16;legacy.BufferDesc.Height=8;legacy.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    legacy.BufferCount=1;legacy.SampleDesc.Count=1;legacy.OutputWindow=(HWND)1;legacy.Windowed=TRUE;
    IDXGISwapChain *second;
    CHECK(D3D11CreateDeviceAndSwapChain(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,7,&legacy,&second,&dev,NULL,&ctx));
    CHECK(IDXGISwapChain_SetFullscreenState(second,TRUE,output));
    BOOL full=FALSE;
    CHECK(IDXGISwapChain_GetFullscreenState(second,&full,NULL));
    VERIFY(full);
    CHECK(IDXGISwapChain_Present(second,0,DXGI_PRESENT_TEST));
    return 0;
}
