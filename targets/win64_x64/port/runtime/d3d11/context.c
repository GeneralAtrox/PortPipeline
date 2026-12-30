/* Immediate-context methods use the SDK vtable indices and Win64 ABI. */
#include "bridge.h"

/* How soon the GPU finishes is host time, which the guest's clock must not
   follow. Wait for the answer, so a poll takes the same guest work each run. */
static u32 result(Machine *m,Obj *o,void *query)
{
    void *out=A(2)?M(A(2),U(3)):NULL;
    HRESULT hr;
    while((hr=ID3D11DeviceContext_GetData(DC,query,out,U(3),0))==S_FALSE){}
    if(m->steady && !hr && out && (o->d.query.Query==D3D11_QUERY_TIMESTAMP ||
       o->d.query.Query==D3D11_QUERY_TIMESTAMP_DISJOINT)){
        static const D3D11_QUERY_DATA_TIMESTAMP_DISJOINT rate={1000000,FALSE};
        u64 now=1000ull*m->d.ms;
        if(o->d.query.Query==D3D11_QUERY_TIMESTAMP) memcpy(out,&now,U(3)<8?U(3):8);
        else memcpy(out,&rate,U(3)<sizeof rate?U(3):sizeof rate);
    }
    return HR(hr);
}

u32 dx_context(Machine *m,UINT k)
{
    u64 a=A(1),b=A(2);
    void *v;
    if(k==49 || (k>=50 && k<=54) || k==118 || k==132 || k==133) dx_dirty(m,a);
    if(k==41 || k==42) dx_outputs(m,1);
    switch(k){
    case 3:return dx_single(m,DEVICE,a);
    case 5:return 0;
    case 12:ID3D11DeviceContext_DrawIndexed(DC,U(1),U(2),(INT)U(3));break;
    case 13:ID3D11DeviceContext_Draw(DC,U(1),U(2));break;
    case 14:case 15:return dx_map(m,k);
    case 20:ID3D11DeviceContext_DrawIndexedInstanced(DC,U(1),U(2),U(3),(INT)U(4),U(5));break;
    case 21:ID3D11DeviceContext_DrawInstanced(DC,U(1),U(2),U(3),U(4));break;
    case 27:case 28:case 29:
        v=HOST(a,QUERY);
        if(!v) return INVALID;
        if(k==27) ID3D11DeviceContext_Begin(DC,v);
        else if(k==28) ID3D11DeviceContext_End(DC,v);
        else return result(m,dx_find(m,a),v);
        return 0;
    case 38:ID3D11DeviceContext_DrawAuto(DC);break;
    case 39:case 40:case 42:
        v=HOST(a,BUF);
        if(!v) return INVALID;
        if(k==42){ID3D11DeviceContext_DispatchIndirect(DC,v,U(2));return 0;}
        if(k==39) ID3D11DeviceContext_DrawIndexedInstancedIndirect(DC,v,U(2));
        else ID3D11DeviceContext_DrawInstancedIndirect(DC,v,U(2));
        break;
    case 41:ID3D11DeviceContext_Dispatch(DC,U(1),U(2),U(3));return 0;
    case 46:case 47:case 48:case 57:case 115:case 116:case 117:return dx_transfer(m,k);
    case 49:
        if(!HOST(a,BUF) || !HOST(A(3),UAV)) return INVALID;
        ID3D11DeviceContext_CopyStructureCount(DC,HOST(a,BUF),U(2),HOST(A(3),UAV));return 0;
    case 50:
        v=HOST(a,RTV);if(!v || !b) return INVALID;
        ID3D11DeviceContext_ClearRenderTargetView(DC,v,(float *)R(b,16));return 0;
    case 51:case 52:
        v=HOST(a,UAV);if(!v || !b) return INVALID;
        if(k==51) ID3D11DeviceContext_ClearUnorderedAccessViewUint(DC,v,(UINT *)R(b,16));
        else ID3D11DeviceContext_ClearUnorderedAccessViewFloat(DC,v,(float *)R(b,16));
        return 0;
    case 53:{
        v=HOST(a,DSV);if(!v) return INVALID;
        float depth;
        memcpy(&depth,&m->cpu.ymm[3],4);
        ID3D11DeviceContext_ClearDepthStencilView(DC,v,U(2),depth,(UINT8)U(4));return 0;
    }
    case 54:
        v=HOST(a,SRV);if(!v) return INVALID;
        ID3D11DeviceContext_GenerateMips(DC,v);return 0;
    case 78:return dx_give(m,dx_state(m)->pipe.layout,a);
    case 83:if(a) PUT(a,4,dx_state(m)->pipe.topology);return 0;
    case 89:{
        Pipeline *p=&dx_state(m)->pipe;
        if(U(1)>8) return INVALID;
        if(b) for(UINT i=0;i<U(1);i++) dx_give(m,p->rt[i],b+8*i);
        if(A(3)) dx_give(m,p->ds,A(3));
        return 0;
    }
    case 94:return dx_give(m,dx_state(m)->pipe.raster,a);
    case 95:case 96:{
        if(!a) return INVALID;
        UINT n=b?(UINT)GET(a,4):0;
        if(n>16) return INVALID;
        if(k==95) ID3D11DeviceContext_RSGetViewports(DC,&n,b?(D3D11_VIEWPORT *)M(b,24ull*n):NULL);
        else ID3D11DeviceContext_RSGetScissorRects(DC,&n,b?(D3D11_RECT *)M(b,16ull*n):NULL);
        PUT(a,4,n);return 0;
    }
    case 111:ID3D11DeviceContext_Flush(DC);return 0;
    case 112:return D3D11_DEVICE_CONTEXT_IMMEDIATE;
    case 113:return 0;
    case 118:case 132:case 133:{
        Obj *o=dx_find(m,a);
        if(!o || !o->parent) return INVALID;
        v=HOST(a,o->kind);
        if(k==118) ID3D11DeviceContext1_DiscardView(gpu(m)->ctx,v);
        if(k==132) ID3D11DeviceContext1_ClearView(gpu(m)->ctx,v,(float *)R(b,16),
                       A(3)?(RECT *)R(A(3),16ull*U(4)):NULL,U(4));
        if(k==133) ID3D11DeviceContext1_DiscardView1(gpu(m)->ctx,v,b?(RECT *)R(b,16ull*U(3)):NULL,U(3));
        return 0;
    }
    default:return dx_bindings(m,k);
    }
    dx_outputs(m,0);m->d.draws++;return 0;
}
