#include "w32_adapter.h"
#include "dx9.h"
#include "w32_windows.h"
#include <d3d9.h>
Device9 nine;

WObject *n_obj(u32 va)
{
    WObject *o=w_lookup_object(va);
    if (o && o->type>=N_API && o->type<=N_BLOCK) return o;
    w_fail("D3D9 receiver",va);
}

void n_set(u32 *slot,u32 va)
{
    if (va) ++n_obj(va)->refs;
    if (*slot) w_release(n_obj(*slot));
    *slot=va;
}

u32 n_query(WObject *o,const u32 *a)
{
    static const GUID *const ids[]={
        &IID_IDirect3D9,&IID_IDirect3DDevice9,&IID_IDirect3DSwapChain9,&IID_IDirect3DSurface9,
        &IID_IDirect3DVolume9,&IID_IDirect3DTexture9,&IID_IDirect3DVolumeTexture9,&IID_IDirect3DCubeTexture9,
        &IID_IDirect3DVertexBuffer9,&IID_IDirect3DIndexBuffer9,&IID_IDirect3DVertexDeclaration9,
        &IID_IDirect3DVertexShader9,&IID_IDirect3DPixelShader9,&IID_IDirect3DQuery9,&IID_IDirect3DStateBlock9};
    if (!a[1] || !a[2] || o->type<N_API || o->type>N_BLOCK) return BAD;
    const u8 *iid=w_ptr(a[1],16,0);
    int resource=o->type>=N_SURF && o->type<=N_IB && o->type!=N_VOLUME;
    int texture=o->type>=N_TEX && o->type<=N_CUBE;
    return w_query(o,a,!memcmp(iid,ids[o->type-N_API],16) ||
        (resource && !memcmp(iid,&IID_IDirect3DResource9,16)) ||
        (texture && !memcmp(iid,&IID_IDirect3DBaseTexture9,16)));
}

u32 n_get(u32 va,u32 out)
{
    if (!out) return BAD;
    if (va) ++n_obj(va)->refs;
    wr32(out,va);
    return 0;
}

u32 w_d3d9(WApi api,const u32 *a)
{
    (void)api;
    return a[0]==31 || a[0]==32 ? w_create(N_API,0)->va : 0;
}

u32 n_mode(u32 i,u32 fmt,u32 out)
{
    u32 w,h;
    if (!out || fmt!=22 || !w_mode(i,&w,&h)) return BAD; /* Only modes a device accepts. */
    wr32(out,w); wr32(out+4,h); wr32(out+8,60); wr32(out+12,fmt);
    return 0;
}

u32 n_caps(u32 out)
{
    if (!w_span(out,sizeof(D3DCAPS9),1)) return BAD;
    D3DCAPS9 caps={0};
    caps.DeviceType=D3DDEVTYPE_HAL;
    caps.DevCaps=D3DDEVCAPS_HWTRANSFORMANDLIGHT|D3DDEVCAPS_HWRASTERIZATION|D3DDEVCAPS_DRAWPRIMITIVES2EX
        |D3DDEVCAPS_CANRENDERAFTERFLIP|D3DDEVCAPS_TEXTUREVIDEOMEMORY;
    caps.PresentationIntervals=D3DPRESENT_INTERVAL_ONE|D3DPRESENT_INTERVAL_IMMEDIATE;
    caps.RasterCaps=D3DPRASTERCAPS_FOGVERTEX|D3DPRASTERCAPS_FOGTABLE|D3DPRASTERCAPS_ZTEST;
    caps.PrimitiveMiscCaps=D3DPMISCCAPS_CULLNONE|D3DPMISCCAPS_CULLCW|D3DPMISCCAPS_CULLCCW;
    caps.TextureCaps=D3DPTEXTURECAPS_ALPHA|D3DPTEXTURECAPS_MIPMAP|D3DPTEXTURECAPS_CUBEMAP|D3DPTEXTURECAPS_VOLUMEMAP;
    caps.TextureFilterCaps=D3DPTFILTERCAPS_MINFPOINT|D3DPTFILTERCAPS_MAGFPOINT|D3DPTFILTERCAPS_MINFLINEAR
        |D3DPTFILTERCAPS_MAGFLINEAR|D3DPTFILTERCAPS_MIPFPOINT|D3DPTFILTERCAPS_MIPFLINEAR;
    caps.TextureFilterCaps|=D3DPTFILTERCAPS_MINFANISOTROPIC|D3DPTFILTERCAPS_MAGFANISOTROPIC;
    caps.RasterCaps|=D3DPRASTERCAPS_ANISOTROPY;
    caps.TextureAddressCaps=caps.VolumeTextureAddressCaps=7|D3DPTADDRESSCAPS_BORDER;
    caps.TextureOpCaps=0xffff|D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR|D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA
        |D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR|D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA
        |D3DTEXOPCAPS_DOTPRODUCT3|D3DTEXOPCAPS_MULTIPLYADD|D3DTEXOPCAPS_LERP;
    caps.PrimitiveMiscCaps|=D3DPMISCCAPS_COLORWRITEENABLE|D3DPMISCCAPS_BLENDOP|D3DPMISCCAPS_TSSARGTEMP
        |D3DPMISCCAPS_PERSTAGECONSTANT|D3DPMISCCAPS_SEPARATEALPHABLEND;
    caps.StencilCaps=0xff|D3DSTENCILCAPS_TWOSIDED;
    caps.RasterCaps|=D3DPRASTERCAPS_MIPMAPLODBIAS|D3DPRASTERCAPS_COLORPERSPECTIVE|D3DPRASTERCAPS_ZFOG;
    caps.StretchRectFilterCaps=D3DPTFILTERCAPS_MINFPOINT|D3DPTFILTERCAPS_MAGFPOINT
        |D3DPTFILTERCAPS_MINFLINEAR|D3DPTFILTERCAPS_MAGFLINEAR;
    caps.NumberOfAdaptersInGroup=1; caps.MaxPointSize=1; caps.MaxTextureRepeat=8192;
    caps.VS20Caps.NumTemps=12; caps.PS20Caps.NumTemps=12; caps.PS20Caps.NumInstructionSlots=96;
    caps.MaxVShaderInstructionsExecuted=256; caps.MaxPShaderInstructionsExecuted=96;
    caps.MaxTextureWidth=caps.MaxTextureHeight=4096; caps.MaxVolumeExtent=256;
    caps.MaxTextureAspectRatio=4096; caps.MaxAnisotropy=16;
    caps.MaxPrimitiveCount=1048576; caps.MaxVertexIndex=1048575;
    caps.RasterCaps|=D3DPRASTERCAPS_SCISSORTEST|D3DPRASTERCAPS_DEPTHBIAS|D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS;
    caps.Caps2|=D3DCAPS2_DYNAMICTEXTURES|D3DCAPS2_CANAUTOGENMIPMAP;
    caps.TextureCaps|=D3DPTEXTURECAPS_MIPCUBEMAP|D3DPTEXTURECAPS_MIPVOLUMEMAP;
    caps.CubeTextureFilterCaps=caps.VolumeTextureFilterCaps=caps.TextureFilterCaps;
    caps.MaxUserClipPlanes=6;
    caps.MaxActiveLights=8; caps.DeclTypes=0x3ff; caps.MaxStreams=16; caps.MaxStreamStride=1024;
    caps.MaxTextureBlendStages=caps.MaxSimultaneousTextures=8;
    caps.SrcBlendCaps=caps.DestBlendCaps=0x7ff|D3DPBLENDCAPS_BLENDFACTOR;
    caps.AlphaCmpCaps=caps.ZCmpCaps=255; caps.MaxVertexShaderConst=256;
    caps.VertexShaderVersion=0xfffe0200; caps.PixelShaderVersion=0xffff0200;
    caps.PixelShader1xMaxValue=8; caps.NumSimultaneousRTs=1;
    memcpy(w_ptr(out,sizeof caps,1),&caps,sizeof caps);
    return 0;
}

static void unbind(void)
{
    n_cursor_reset();
    u32 *refs[]={&nine.vs,&nine.ps,&nine.decl,&nine.ib,&nine.target,&nine.depth,&nine.back,&nine.swap};
    for (u32 i=0;i<sizeof refs/sizeof *refs;++i) n_set(refs[i],0);
    for (u32 i=0;i<16;++i) n_set(&nine.streams[i].vb,0);
    for (u32 i=0;i<16;++i) n_set(nine.tex+i,0);
}

/* The D3D9 render states on top of the ones it shares with D3D7. D3D11
 * refuses a blend state without its operation and write mask. */
void n_defaults(u32 width,u32 height)
{
    ff_defaults(&nine.ff,width,height);
    u32 *r=nine.ff.rs;
    r[53]=r[54]=r[55]=r[171]=1;
    r[56]=r[189]=8;
    r[58]=r[59]=UINT32_MAX;
    r[168]=15; r[193]=UINT32_MAX;
    r[186]=r[187]=r[188]=1;
    r[207]=2; r[208]=r[209]=1;
}

u32 n_reset(u32 params)
{
    u32 p[14];
    if (!params || nine.scene || nine.recording || nine.active_queries) return BAD;
    memcpy(p,w_ptr(params,sizeof p,0),sizeof p);
    if (!p[0]) p[0]=w_width ? w_width : 640;
    if (!p[1]) p[1]=w_height ? w_height : 480;
    if (!p[2]) p[2]=22;
    if (p[4] || p[3]>1 || (p[2]!=21 && p[2]!=22)) {
        port_log("D3D9 refused present: %ux%u format=%u buffers=%u samples=%u\n",p[0],p[1],p[2],p[3],p[4]);
        return UNSUP;
    }
    u32 addr=w_alloc(8);
    u32 hr=n_image(N_SURF,p[0],p[1],1,1,1,p[2],0,addr);
    if (hr) return hr;
    if (p[9] && (hr=n_image(N_SURF,p[0],p[1],1,1,2,p[10],0,addr+4))!=0) {
        w_release(n_obj(rd32(addr))); return hr;
    }
    unbind();
    /* A boot replay starts with the same blank backbuffer as first use,
     * even when the previous timeline left a complete frame on the GPU. */
    if (g_gfx.draw_rtv) ff_clear(1,0,1,0);
    nine=(Device9){.api=nine.api,.device=nine.device,.back=rd32(addr),.depth=p[9] ? rd32(addr+4) : 0};
    n_set(&nine.target,nine.back);
    nine.swap=w_create(N_SWAP,0)->va;
    memcpy(nine.params,p,sizeof p); memcpy(w_ptr(params,sizeof p,1),p,sizeof p);
    n_defaults(p[0],p[1]);
    nine.scissor[2]=p[0]; nine.scissor[3]=p[1];
    for (u32 i=0;i<16;++i) nine.streams[i].freq=1;
    nine.ff.rs[7]=!!p[9];
    for (u32 k=0;k<3;++k) for (u32 j=0;j<4;++j) nine.world[k][5*j]=1;
    for (u32 k=0;k<8;++k) for (u32 j=0;j<4;++j) nine.transform[k][5*j]=1;
    for (u32 k=0;k<16;++k) {
        u32 *s=nine.sampler[k];
        s[1]=s[2]=s[3]=s[5]=s[6]=s[10]=1;
    }
    return 0;
}

static u32 factory(WObject *o,u32 slot,const u32 *a)
{
    if (!slot) return n_query(o,a);
    if (slot==4) return 1;
    if (a[1]) return slot==6 || slot==15 ? 0 : BAD;
    switch (slot) {
    case 5: {
        /* Match the guest DirectDraw/DxDiag adapter. The PE32 identifier
         * ends at WHQLLevel, without the host ABI's trailing padding. */
        static const u32 guid[]={0x5a8a5254,0x42314430,0x90183495,0x21321414};
        if (!w_span(a[3],1100,1)) return BAD;
        u8 *id=w_ptr(a[3],1100,1);
        memset(id,0,1100);
        memcpy(id,"d3d9.dll",9); memcpy(id+512,W_ADAPTER_NAME,sizeof W_ADAPTER_NAME);
        memcpy(id+1024,"\\\\.\\DISPLAY1",13);
        wr32(a[3]+1060,0x90000);
        memcpy(id+1080,guid,sizeof guid);
        wr32(a[3]+1064,0x1414); wr32(a[3]+1068,0x8c); return 0;
    }
    case 6: {
        u32 n=0,w,h;
        while (a[2]==22 && w_mode(n,&w,&h)) ++n;
        return n;
    }
    case 7: return n_mode(a[3],a[2],a[4]);
    case 8: return n_mode(0,22,a[2]);
    case 9: return a[3]==22 && (a[4]==21 || a[4]==22 || (!a[4] && a[5])) ? 0 : UNSUP;
    case 10:
        if (a[3]!=22 || (a[5]!=1 && a[5]!=3 && a[5]!=4 && a[5]!=5)) return UNSUP;
        return n_format(N_SURF+a[5]-1,a[4],a[6]) ? 0 : UNSUP;
    case 11: if (a[5]) return UNSUP; if (a[6]) wr32(a[6],1); return 0;
    case 12: return a[3]==22 && n_format(N_SURF,1,a[4]) && n_format(N_SURF,2,a[5]) ? 0 : UNSUP;
    case 14: return n_caps(a[3]);
    case 15: return 1;
    case 16: {
        if (nine.device || !a[6]) return BAD;
        u32 hr=n_reset(a[5]);
        if (hr) return hr;
        XbCpu *cpu=&w_thread->cpu;
        u32 previous=cpu->fcw;
        if (!(a[4]&D3DCREATE_FPU_PRESERVE)) cpu->fcw=0x007fu;
        port_log("D3D9 CreateDevice flags=%08x FPU_PRESERVE=%u guest FCW=%04x->%04x\n",
            a[4],(u32)!!(a[4]&D3DCREATE_FPU_PRESERVE),previous,cpu->fcw);
        nine.device=w_create(N_DEVICE,a[6])->va;
        n_set(&nine.api,o->va);
        return 0;
    }
    default: return UNSUP;
    }
}

static void drop_device(WObject *o)
{
    (void)o;
    if (nine.recording) w_release(n_obj(nine.recording));
    unbind(); n_set(&nine.api,0); nine.device=0;
    n_draw_close(); n_purge(); n_forget();
}

static void state(Snapshot *s)
{
    n_query_state(s);
    SAVE(nine);
    n_state_targets(s);
    n_cursor_state(s);
    if (s->load) n_forget();
}

static void close_pack(void) { n_draw_close(); n_purge(); n_forget(); n_queries_close(); }

static const WClass classes[]={
    {N_API,factory,NULL,{3,1,1,2,1,4,3,5,3,6,7,7,6,5,4,2,7}},
    {N_DEVICE,n_device,drop_device,{
        3,1,1,1,1,1,2,2,3,2,4,4,2,3,3,1,2,5,5,3,
        2,4,3,9,10,8,7,7,9,9,5,3,3,3,6,4,7,3,3,2,
        2,1,1,7,3,3,3,2,2,2,2,3,3,3,3,3,3,3,3,3,
        1,2,2,2,3,3,4,4,4,4,2,1,3,3,2,2,2,2,1,2,
        1,4,7,5,9,7,3,2,2,2,2,3,2,2,4,4,4,4,4,4,
        5,5,3,3,2,2,3,2,2,4,4,4,4,4,4,4,2,8,3}},
    {N_SWAP,n_device,NULL,{3,1,1,6,2,4,2,2,2,2}},
    {N_SURF,n_resource,n_drop,{3,1,1,2,5,4,2,2,1,1,1,3,2,4,1,2,2}},
    {N_VOLUME,n_resource,n_drop,{3,1,1,2,5,4,2,3,2,4,1}},
    {N_TEX,n_resource,n_drop,{3,1,1,2,5,4,2,2,1,1,1,2,1,1,2,1,1,3,3,5,2,2}},
    {N_VTEX,n_resource,n_drop,{3,1,1,2,5,4,2,2,1,1,1,2,1,1,2,1,1,3,3,5,2,2}},
    {N_CUBE,n_resource,n_drop,{3,1,1,2,5,4,2,2,1,1,1,2,1,1,2,1,1,3,4,6,3,3}},
    {N_VB,n_resource,n_drop,{3,1,1,2,5,4,2,2,1,1,1,5,1,2}},
    {N_IB,n_resource,n_drop,{3,1,1,2,5,4,2,2,1,1,1,5,1,2}},
    {N_DECL,n_resource,n_drop,{3,1,1,2,3}},
    {N_VS,n_resource,n_drop,{3,1,1,2,3}},
    {N_PS,n_resource,n_drop,{3,1,1,2,3}},
    {N_BLOCK,n_block_method,n_drop_block,{3,1,1,2,1,1}},
    {N_QUERY,n_resource,n_drop_query,{3,1,1,2,1,1,2,4}},
    {0}
};
const WPack w_pack_d3d9={.classes=classes,.state=state,.close=close_pack};
