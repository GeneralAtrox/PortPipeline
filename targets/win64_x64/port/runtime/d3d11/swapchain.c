/* A stable copy of the last submitted frame allows delayed capture even
   when the game has already started drawing the next back buffer. */
#include "bridge.h"

static ID3D11Texture2D *texture(D3D11_TEXTURE2D_DESC d)
{
    ID3D11Texture2D *t=NULL;
    d.SampleDesc.Count=1;d.SampleDesc.Quality=0;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    if(FAILED(ID3D11Device_CreateTexture2D(DEV,&d,NULL,&t))) return NULL;
    return t;
}
int dx_frame(Machine *m)
{
    State *s=dx_state(m);
    Obj *o=object(m,s->back);
    if(!o) return 1;
    Host *h=gpu(m);
    D3D11_TEXTURE2D_DESC d=o->d.t2;
    h->frame=texture(d);
    if(!h->frame) return 0;
    m->capture_gpu=dx_capture;
    u64 bytes=4ull*d.Width*d.Height;
    u32 *src=(u32 *)R(m->d.framebuffer,bytes),*data=malloc(bytes);
    if(!data) return 0;
    int rgba=d.Format==28 || d.Format==29;
    for(u64 i=0;i<bytes/4;i++){
        u32 x=src[i];
        data[i]=rgba?(x&0xff00ff00)|((x>>16)&255)|((x&255)<<16):x;
    }
    ID3D11DeviceContext_UpdateSubresource(DC,(ID3D11Resource *)h->frame,0,NULL,data,d.Width*4,0);
    free(data);return 1;
}
static u32 resize(Machine *m,DXGI_SWAP_CHAIN_DESC *desc,DXGI_SWAP_CHAIN_DESC1 *d)
{
    State *s=dx_state(m);
    Host *h=gpu(m);
    if(!d->Width) d->Width=m->d.ww?m->d.ww:1280;
    if(!d->Height) d->Height=m->d.wh?m->d.wh:720;
    if(!d->SampleDesc.Count) d->SampleDesc.Count=1;
    if(!d->BufferCount) d->BufferCount=1;
    UINT f=d->Format;
    if(d->Width>16384 || d->Height>16384 || (f!=28 && f!=29 && f!=87 && f!=91 && f!=88))
        return HR(DXGI_ERROR_UNSUPPORTED);
    desc->BufferDesc.Width=d->Width;desc->BufferDesc.Height=d->Height;
    desc->BufferDesc.Format=d->Format;desc->SampleDesc=d->SampleDesc;
    desc->BufferUsage=d->BufferUsage;desc->BufferCount=d->BufferCount;
    desc->SwapEffect=d->SwapEffect;desc->Flags=d->Flags;
    Obj *o=dx_new(m,TEX2);
    if(!o) return OOM;
    D3D11_TEXTURE2D_DESC *t=&o->d.t2;
    t->Width=d->Width;t->Height=d->Height;t->MipLevels=t->ArraySize=1;
    t->Format=d->Format;t->SampleDesc=d->SampleDesc;
    t->BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    if(d->BufferUsage&DXGI_USAGE_UNORDERED_ACCESS) t->BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
    u32 hr=dx_create(m,o,NULL);
    if(hr){dx_drop(m,o->va);return hr;}
    ID3D11Texture2D *frame=texture(*t);
    u64 fb=frame?w_alloc(m,4ull*t->Width*t->Height):0;
    if(!fb){DROP(frame);dx_drop(m,o->va);return OOM;}
    h->frame_dirty=1;h->back_matches=0;
    DROP(h->frame);DROP(h->stage);h->stage=NULL;h->frame=frame;
    dx_drop(m,s->back);s->back=o->va;
    s->modern=*d;s->chain=*desc;
    w_free(m,m->d.framebuffer);m->d.framebuffer=fb;
    m->d.width=t->Width;m->d.height=t->Height;m->capture_gpu=dx_capture;
    return 0;
}

u32 dx_chain(Machine *m,u64 a,u64 out,u64 hwnd,u64 fs)
{
    if(!a || !out || dx_state(m)->single[CHAIN]) return INVALID;
    DXGI_SWAP_CHAIN_DESC desc={0};
    DXGI_SWAP_CHAIN_DESC1 d={0};
    if(hwnd){
        d=*DX_IN(DXGI_SWAP_CHAIN_DESC1,a);
        desc.OutputWindow=(HWND)hwnd;desc.Windowed=TRUE;
        if(fs){
            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *f=DX_IN(DXGI_SWAP_CHAIN_FULLSCREEN_DESC,fs);
            desc.Windowed=f->Windowed;desc.BufferDesc.RefreshRate=f->RefreshRate;
            desc.BufferDesc.Scaling=f->Scaling;desc.BufferDesc.ScanlineOrdering=f->ScanlineOrdering;
        }
    }else{
        desc=*DX_IN(DXGI_SWAP_CHAIN_DESC,a);
        d.Width=desc.BufferDesc.Width;d.Height=desc.BufferDesc.Height;
        d.Format=desc.BufferDesc.Format;d.SampleDesc=desc.SampleDesc;
        d.BufferUsage=desc.BufferUsage;d.BufferCount=desc.BufferCount;
        d.SwapEffect=desc.SwapEffect;d.Flags=desc.Flags;
    }
    u32 hr=resize(m,&desc,&d);
    return hr?hr:dx_single(m,CHAIN,out);
}

int dx_capture(Machine *m)
{
    Host *h=gpu(m);
    State *s=dx_state(m);
    UINT w=s->modern.Width,height=s->modern.Height;
    if(!h->frame) return 0;
    if(!h->frame_dirty) return 1;
    if(!h->stage){
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(h->frame,&d);
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(ID3D11Device_CreateTexture2D(DEV,&d,NULL,&h->stage))) return 0;
    }
    gfx_lock();
    ID3D11Resource *stage=(ID3D11Resource *)h->stage;
    ID3D11DeviceContext_CopyResource(DC,stage,(ID3D11Resource *)h->frame);
    D3D11_MAPPED_SUBRESOURCE map;
    HRESULT hr=ID3D11DeviceContext_Map(DC,stage,0,D3D11_MAP_READ,0,&map);
    if(SUCCEEDED(hr)){
        u32 *dst=(u32 *)M(m->d.framebuffer,4ull*w*height);
        for(UINT y=0;y<height;y++){
            u32 *src=(u32 *)((u8 *)map.pData+(u64)y*map.RowPitch);
            if(s->modern.Format==28 || s->modern.Format==29){
                for(UINT i=0;i<w;i++){
                    u32 x=src[i];
                    dst[i]=(x&0xff00ff00)|((x>>16)&255)|((x&255)<<16);
                }
            }else memcpy(dst,src,4ull*w);
            dst+=w;
        }
        if(h->back_matches && s->back && s->modern.SampleDesc.Count==1){
            Obj *back=object(m,s->back);
            dx_upload(m,back,0,NULL,dx_shape(back,0),map.pData,map.RowPitch,map.DepthPitch);
        }
        h->readbacks++;h->frame_dirty=0;
        ID3D11DeviceContext_Unmap(DC,stage,0);
    }
    gfx_unlock();return SUCCEEDED(hr);
}
static u32 present(Machine *m)
{
    Host *h=gpu(m);
    State *s=dx_state(m);
    ID3D11Resource *target=HOST(s->back,TEX2),*frame=(ID3D11Resource *)h->frame;
    if(!target || !frame) return FAILDX;
    gfx_lock();
    if(s->modern.SampleDesc.Count>1)
        ID3D11DeviceContext_ResolveSubresource(DC,frame,0,target,0,s->modern.Format);
    else ID3D11DeviceContext_CopyResource(DC,frame,target);
    gfx_unlock();
    h->frame_dirty=h->back_matches=1;
    if(!m->post_gpu && !dx_capture(m)) return FAILDX;
    w_refresh(&m->d);
    if(m->post_gpu) m->post_gpu(m,frame);
    else if(m->present) m->present(m);
    m->posted=1;return 0;
}
u32 dx_swap(Machine *m,UINT k)
{
    State *s=dx_state(m);
    u64 a=A(1),b=A(2);
    DXGI_SWAP_CHAIN_DESC desc=s->chain;
    DXGI_SWAP_CHAIN_DESC1 d=s->modern;
    switch(k){
    case 6:return dx_interface(m,FACTORY,a,b);
    case 7:return dx_interface(m,DEVICE,a,b);
    case 8:case 22:return b&DXGI_PRESENT_TEST?0:present(m);
    case 9:
        if(U(1)) return INVALID;
        return b?dx_query(m,object(m,s->back),b,A(3)):dx_give(m,s->back,A(3));
    case 10:s->chain.Windowed=!U(1);return 0;
    case 11:
        if(a) PUT(a,4,!desc.Windowed);
        if(b && !desc.Windowed) return dx_single(m,OUTPUT,b);
        if(b) PUT(b,8,0);
        return 0;
    case 12:if(!a) return INVALID;memcpy(M(a,sizeof desc),&desc,sizeof desc);return 0;
    case 13:case 39:
        if(U(1)) d.BufferCount=U(1);
        d.Width=U(2);d.Height=U(3);
        if(U(4)) d.Format=(DXGI_FORMAT)U(4);
        d.Flags=U(5);return resize(m,&desc,&d);
    case 14:
        if(!a) return INVALID;
        s->chain.BufferDesc.RefreshRate=DX_IN(DXGI_MODE_DESC,a)->RefreshRate;return 0;
    case 15:case 24:return dx_single(m,OUTPUT,a);
    case 17:if(a) PUT(a,4,m->d.frames);return 0;
    case 18:if(!a) return INVALID;memcpy(M(a,sizeof d),&d,sizeof d);return 0;
    case 19:{
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC f={desc.BufferDesc.RefreshRate,desc.BufferDesc.ScanlineOrdering,
                                         desc.BufferDesc.Scaling,desc.Windowed};
        if(!a) return INVALID;
        memcpy(M(a,sizeof f),&f,sizeof f);return 0;
    }
    case 20:if(a) PUT(a,8,desc.OutputWindow);return 0;
    case 31:s->latency=U(1);return 0;
    case 32:if(a) PUT(a,4,s->latency);return 0;
    case 33:case 36:return 0;
    case 37:if(b) PUT(b,4,U(1)==0);return 0;
    case 38:return U(1)?HR(DXGI_ERROR_UNSUPPORTED):0;
    default:return UNSUPPORTED;
    }
}
