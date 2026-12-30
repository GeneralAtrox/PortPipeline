/* The virtual display as a DXGI output: one 60 Hz SDR monitor at (0,0) with
   the size that USER32 reports. The user's monitors are never enumerated. */
#include "bridge.h"
#include <dxgi1_6.h>

static DXGI_MODE_DESC1 current(Machine *m,DXGI_FORMAT format)
{
    DXGI_MODE_DESC1 mode={0};
    mode.Width=m->d.width?m->d.width:1280;mode.Height=m->d.height?m->d.height:720;
    mode.RefreshRate.Numerator=60;mode.RefreshRate.Denominator=1;mode.Format=format;
    mode.ScanlineOrdering=DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE;return mode;
}
static u32 modes(Machine *m,size_t size)
{
    u64 count=A(3),out=A(4);
    if(!count) return HR(DXGI_ERROR_INVALID_CALL);
    if(out && !GET(count,4)) return HR(DXGI_ERROR_MORE_DATA);
    DXGI_MODE_DESC1 mode=current(m,(DXGI_FORMAT)U(1));
    if(out) memcpy(M(out,size),&mode,size);
    PUT(count,4,1);return 0;
}
static u32 describe(Machine *m,u64 out,int extended)
{
    if(!out) return HR(DXGI_ERROR_INVALID_CALL);
    DXGI_MODE_DESC1 mode=current(m,DXGI_FORMAT_UNKNOWN);
    DXGI_OUTPUT_DESC1 d={0};
    wcscpy(d.DeviceName,L"DISPLAY");
    d.DesktopCoordinates.right=(LONG)mode.Width;d.DesktopCoordinates.bottom=(LONG)mode.Height;
    d.AttachedToDesktop=TRUE;d.Rotation=DXGI_MODE_ROTATION_IDENTITY;d.Monitor=(HMONITOR)1;
    d.BitsPerColor=8;d.ColorSpace=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    d.RedPrimary[0]=0.64f;d.RedPrimary[1]=0.33f;d.GreenPrimary[0]=0.3f;d.GreenPrimary[1]=0.6f;
    d.BluePrimary[0]=0.15f;d.BluePrimary[1]=0.06f;d.WhitePoint[0]=0.3127f;d.WhitePoint[1]=0.329f;
    d.MinLuminance=0.5f;d.MaxLuminance=d.MaxFullFrameLuminance=270.f;
    size_t n=extended?sizeof d:sizeof(DXGI_OUTPUT_DESC);
    memcpy(M(out,n),&d,n);return 0;
}
u32 d12_new_output(Machine *m,Object *adapter,u64 out)
{
    if(!out) return ARG;
    PUT(out,8,0);
    Object *o=d12_new(m,OUTPUT);
    if(!o) return OOM;
    o->parent=hold(m,adapter->va);PUT(out,8,o->va);return 0;
}
u64 d12_output(Machine *m,Object *o,UINT k)
{
    u64 a=A(1),b=A(2);
    switch(k){
    case 6:return d12_query(m,obj(m,o->parent),a,b);
    case 7:return describe(m,a,0);
    case 8:return modes(m,sizeof(DXGI_MODE_DESC));
    case 9:case 20:{
        if(!a || !b) return HR(DXGI_ERROR_INVALID_CALL);
        DXGI_MODE_DESC1 mode=current(m,IN12(DXGI_MODE_DESC,a)->Format);
        size_t n=k==9?sizeof(DXGI_MODE_DESC):sizeof mode;
        if(!mode.Format) mode.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        memcpy(M(b,n),&mode,n);return 0;
    }
    case 10:case 11:case 12:return 0; /* Pacing and ownership belong to the base window. */
    case 19:return modes(m,sizeof(DXGI_MODE_DESC1));
    case 23:return 0; /* No overlays. */
    case 24:if(A(3)) PUT(A(3),4,0);return 0;
    case 25:if(A(4)) PUT(A(4),4,0);return 0;
    case 27:return describe(m,a,1);
    case 28:if(!a) return ARG;PUT(a,4,0);return 0;
    default:return UNSUPPORTED;
    }
}
