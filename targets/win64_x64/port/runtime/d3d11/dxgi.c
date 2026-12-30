/* Expose the adapter actually selected by port/base. WARP and headless
   hosts have a virtual display, with the same guest-only monitor handles. */
#include "bridge.h"
#define IID(t) IsEqualIID(iid,&IID_##t)
u32 dx_query(Machine *m,Obj *o,u64 a,u64 out)
{
    if(!out) return HR(E_POINTER);
    PUT(out,8,0);
    if(!a) return INVALID;
    const GUID *iid=DX_IN(GUID,a);
    static const GUID unknown={0,0,0,{192,0,0,0,0,0,0,70}};
    static const GUID *const ids[]={NULL,&IID_IDXGIFactory,&IID_IDXGIAdapter,&IID_IDXGIOutput,
        &IID_IDXGIDevice,&IID_ID3D11Device,&IID_ID3D11DeviceContext,&IID_IDXGISwapChain,
        &IID_ID3D11Buffer,&IID_ID3D11Texture1D,&IID_ID3D11Texture2D,&IID_ID3D11Texture3D,
        &IID_ID3D11ShaderResourceView,&IID_ID3D11UnorderedAccessView,&IID_ID3D11RenderTargetView,
        &IID_ID3D11DepthStencilView,&IID_ID3D11InputLayout,&IID_ID3D11VertexShader,
        &IID_ID3D11GeometryShader,&IID_ID3D11PixelShader,&IID_ID3D11HullShader,
        &IID_ID3D11DomainShader,&IID_ID3D11ComputeShader,&IID_ID3D11BlendState,
        &IID_ID3D11DepthStencilState,&IID_ID3D11RasterizerState,&IID_ID3D11SamplerState,
        &IID_ID3D11Query,&IID_ID3D10Blob,&IID_ID3D11BlendState1,&IID_ID3D11RasterizerState1};
    UINT k=o->kind;
    if(k>=sizeof ids/sizeof *ids || !k) return INVALID;
    if((k==DEVICE || k==DXDEV) && (IID(IDXGIDevice) || IID(IDXGIDevice1)))
        return dx_single(m,DXDEV,out);
    if(k==DXDEV && (IID(ID3D11Device) || IID(ID3D11Device1) || IsEqualIID(iid,&unknown)))
        return dx_single(m,DEVICE,out);
    if(IsEqualIID(iid,&unknown) || IsEqualIID(iid,ids[k]) ||
       ((k<=DXDEV || k==CHAIN) && IID(IDXGIObject)) ||
       ((k==CTX || (k>=BUF && k!=BYTECODE)) && IID(ID3D11DeviceChild)) ||
       (resource(k) && IID(ID3D11Resource)) || (k>=SRV && k<=DSV && IID(ID3D11View)) ||
       (k==DEVICE && IID(ID3D11Device1)) || (k==CTX && IID(ID3D11DeviceContext1)) ||
       (k==ADAPTER && (IID(IDXGIAdapter1) || IID(IDXGIAdapter2) || IID(IDXGIAdapter3))) ||
       (k==OUTPUT && (IID(IDXGIOutput1) || IID(IDXGIOutput6))) ||
       (k==FACTORY && (IID(IDXGIFactory1) || IID(IDXGIFactory2) || IID(IDXGIFactory3) ||
                       IID(IDXGIFactory4) || IID(IDXGIFactory5) || IID(IDXGIFactory6))) ||
       (k==CHAIN && (IID(IDXGISwapChain1) || IID(IDXGISwapChain2) || IID(IDXGISwapChain3))) ||
       (k==BLEND1 && IID(ID3D11BlendState)) || (k==RASTER1 && IID(ID3D11RasterizerState)))
        return dx_give(m,o->va,out);
    return HR(E_NOINTERFACE);
}

u32 dx_interface(Machine *m,u32 kind,u64 iid,u64 out)
{
    u32 hr=dx_single(m,kind,out);
    if(hr || !iid) return hr;
    Obj *o=object(m,GET(out,8));
    hr=dx_query(m,o,iid,out);
    dx_drop(m,o->va);
    return hr;
}

static u32 adapter(Machine *m,UINT k)
{
    IDXGIAdapter *p=gpu(m)->adapter;
    u64 a=A(1),b=A(2);
    if(k==7) return U(1)?HR(DXGI_ERROR_NOT_FOUND):dx_single(m,OUTPUT,b);
    if(k==8) return HR(IDXGIAdapter_GetDesc(p,DX_OUT(DXGI_ADAPTER_DESC,a)));
    if(k==9) return HR(IDXGIAdapter_CheckInterfaceSupport(p,DX_IN(GUID,a),DX_OUT(LARGE_INTEGER,b)));
    IDXGIAdapter3 *q=NULL;
    HRESULT hr=IDXGIAdapter_QueryInterface(p,&IID_IDXGIAdapter3,(void **)&q);
    if(FAILED(hr)) return HR(hr);
    switch(k){
    case 10:hr=IDXGIAdapter3_GetDesc1(q,DX_OUT(DXGI_ADAPTER_DESC1,a));break;
    case 11:hr=IDXGIAdapter3_GetDesc2(q,DX_OUT(DXGI_ADAPTER_DESC2,a));break;
    case 14:hr=IDXGIAdapter3_QueryVideoMemoryInfo(q,U(1),(DXGI_MEMORY_SEGMENT_GROUP)U(2),
                 DX_OUT(DXGI_QUERY_VIDEO_MEMORY_INFO,A(3)));break;
    default:hr=E_NOTIMPL;
    }
    DROP(q);return HR(hr);
}
static u32 output(Machine *m,UINT k)
{
    IDXGIOutput *p=gpu(m)->output;
    u64 a=A(1),b=A(2);
    if(k==7 || k==27){
        DXGI_OUTPUT_DESC d={0};
        if(!a) return INVALID;
        if(p){
            HRESULT hr=IDXGIOutput_GetDesc(p,&d);
            if(FAILED(hr)) return HR(hr);
        }else{
            wcscpy_s(d.DeviceName,32,L"\\\\.\\DISPLAY1");
            d.DesktopCoordinates.right=1280;d.DesktopCoordinates.bottom=720;
            d.AttachedToDesktop=TRUE;d.Rotation=DXGI_MODE_ROTATION_IDENTITY;
        }
        d.Monitor=(HMONITOR)(uintptr_t)1;
        if(k==7) memcpy(M(a,sizeof d),&d,sizeof d);
        else{
            DXGI_OUTPUT_DESC1 d1={0};
            memcpy(&d1,&d,sizeof d);d1.BitsPerColor=8;
            memcpy(M(a,sizeof d1),&d1,sizeof d1);
        }
        return 0;
    }
    if(k==8 || k==19){
        if(!A(3)) return INVALID;
        UINT *n=DX_OUT(UINT,A(3));
        u64 dst=A(4);
        if(p && k==8) return HR(IDXGIOutput_GetDisplayModeList(p,(DXGI_FORMAT)a,U(2),n,
            dst?(DXGI_MODE_DESC *)M(dst,(u64)*n*sizeof(DXGI_MODE_DESC)):NULL));
        UINT cap=dst?*n:0;
        *n=1;
        if(!dst) return 0;
        if(!cap) return HR(DXGI_ERROR_MORE_DATA);
        DXGI_MODE_DESC1 d={1280,720,{60,1},(DXGI_FORMAT)a,DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE,
                           DXGI_MODE_SCALING_UNSPECIFIED,FALSE};
        size_t len=k==8?sizeof(DXGI_MODE_DESC):sizeof d;
        memcpy(M(dst,len),&d,len);return 0;
    }
    if(k==9 || k==20){
        if(!a || !b) return INVALID;
        if(p && k==9) return HR(IDXGIOutput_FindClosestMatchingMode(p,DX_IN(DXGI_MODE_DESC,a),
            DX_OUT(DXGI_MODE_DESC,b),A(3)?(IUnknown *)DEV:NULL));
        size_t len=k==9?sizeof(DXGI_MODE_DESC):sizeof(DXGI_MODE_DESC1);
        memmove(M(b,len),R(a,len),len);
        DXGI_MODE_DESC *d=DX_OUT(DXGI_MODE_DESC,b);
        if(!d->Width){d->Width=1280;d->Height=720;}
        if(!d->Format) d->Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        d->RefreshRate.Numerator=60;d->RefreshRate.Denominator=1;return 0;
    }
    if(k==10) return 0;
    return UNSUPPORTED;
}
u32 dx_gi(Machine *m,Obj *o,UINT k)
{
    State *s=dx_state(m);
    u64 a=A(1),b=A(2);
    if(k==6){
        if(o->kind==FACTORY) return HR(E_NOINTERFACE);
        return dx_interface(m,o->kind==ADAPTER || o->kind==CHAIN?FACTORY:ADAPTER,a,b);
    }
    if(o->kind==ADAPTER) return adapter(m,k);
    if(o->kind==OUTPUT) return output(m,k);
    if(o->kind==DXDEV){
        if(k==7) return dx_single(m,ADAPTER,a);
        /* Scheduling requests are local to the guest. The base also uses
           this device and controls the physical presentation queue. */
        if(k==10){
            INT priority=(INT)U(1);
            if(priority< -7 || priority>7) return INVALID;
            s->priority=priority;return 0;
        }
        if(k==11 && a){PUT(a,4,(u32)s->priority);return 0;}
        if(k==12){
            if(U(1)>16) return INVALID;
            s->latency=U(1)?U(1):3;return 0;
        }
        if(k==13 && a){PUT(a,4,s->latency);return 0;}
        return UNSUPPORTED;
    }
    switch(k){
    case 7:case 12:case 29:
        if(U(1)) return HR(DXGI_ERROR_NOT_FOUND);
        return k==29?dx_interface(m,ADAPTER,A(3),A(4)):dx_single(m,ADAPTER,b);
    case 8:s->window=a;return 0;
    case 9:if(!a) return INVALID;PUT(a,8,s->window);return 0;
    case 10:case 15:
        if(!a || a!=s->single[DEVICE]) return INVALID;
        return k==10?dx_chain(m,b,A(3),0,0):dx_chain(m,A(3),A(6),b,A(4));
    case 13:return 1;
    case 14:case 25:return 0;
    case 26:{
        DXGI_ADAPTER_DESC desc;
        if(FAILED(IDXGIAdapter_GetDesc(gpu(m)->adapter,&desc)) ||
           memcmp(&desc.AdapterLuid,&a,sizeof a)) return HR(DXGI_ERROR_NOT_FOUND);
        return dx_interface(m,ADAPTER,b,A(3));
    }
    case 27:return dx_interface(m,ADAPTER,a,b);
    case 28:
        if(U(1)!=DXGI_FEATURE_PRESENT_ALLOW_TEARING || !b || U(3)!=4) return INVALID;
        PUT(b,4,FALSE);return 0;
    default:return UNSUPPORTED;
    }
}
