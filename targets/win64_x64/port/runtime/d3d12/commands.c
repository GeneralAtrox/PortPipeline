/* Only the current recording of each command list survives Reset. Inline
   arrays are copied by value before returning to translated guest code. */
#include "bridge.h"

typedef struct Command {UINT op,bytes;u64 a,b,c,d,e,f;} Command;
static Command *append(Machine *m,Object *o,UINT k)
{
    Command c={k,0,A(1),A(2),A(3),0,0,0};
    if(k==12 || k==13 || k==15 || k==16 || k==19 || k==35 || k==36 || (k>=46 && k<=48)) c.d=A(4);
    if(k==13 || k==15 || k==16 || k==19 || k==47) c.e=A(5);
    if(k==16 || k==47) c.f=A(6);
    if(k==49 || k==50 || k==54 || k==59){c.d=A(4);c.e=A(5);c.f=A(6);}
    u64 x=0,y=0,n=0,z=0;
    UINT a=(UINT)c.a,b=(UINT)c.b;
    if(((k==21 || k==22) && a>D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) ||
       (k==28 && a>2) || (k==46 && a>8) || (k==26 && a>LIMIT)) return NULL;
    if(k>=33 && k<=42 && a>=64) return NULL;
    if((k==33 || k==34) && (UINT)c.c>=64) return NULL;
    if((k==35 || k==36) && (b>64 || (UINT)c.d>64-b)) return NULL;
    switch(k){
    case 16:x=c.a;n=sizeof(D3D12_TEXTURE_COPY_LOCATION);y=c.e;z=n;break;
    case 21:x=c.b;n=a*sizeof(D3D12_VIEWPORT);break;
    case 22:x=c.b;n=a*sizeof(RECT);break;
    case 23:x=c.a;n=x?16:0;break;
    case 26:x=c.b;n=a*sizeof(D3D12_RESOURCE_BARRIER);break;
    case 28:x=c.b;n=a*8ull;break;
    case 35:case 36:x=c.c;n=b*4ull;break;
    case 43:x=c.a;n=x?sizeof(D3D12_INDEX_BUFFER_VIEW):0;break;
    case 44:x=c.c;n=x?b*sizeof(D3D12_VERTEX_BUFFER_VIEW):0;break;
    case 46:x=c.b;n=((UINT)c.c && a?1:a)*8ull;if(c.d) c.d=GET(c.d,8);break;
    case 47:
        c.c=m->cpu.ymm[3].q[0];x=c.f;n=(UINT)c.e*sizeof(RECT);break;
    case 49:case 50:x=c.d;n=16;y=c.f;z=(UINT)c.e*sizeof(RECT);break;
    case 51:
        if((x=c.b)!=0){
            const D3D12_DISCARD_REGION *region=IN12(D3D12_DISCARD_REGION,x);
            n=sizeof(*region);y=(u64)region->pRects;z=region->NumRects*(u64)sizeof(RECT);
        }
        break;
    case 48:x=c.b;n=16;y=c.d;z=(UINT)c.c*sizeof(RECT);break;
    }
    u64 box=k==16 && c.f?sizeof(D3D12_BOX):0;
    u64 bytes=(sizeof(c)+n+z+box+7)&~7ull;
    if((!x && n) || (!y && z) || bytes>CAP64) return NULL;
    if(o->size+bytes>o->list.capacity){
        if(m->pending_fault) return NULL; /* Grow only on the service owner. */
        u64 cap=o->list.capacity?o->list.capacity:1024;
        while(cap<o->size+bytes) cap*=2;
        u64 p=w_alloc(m,cap);
        if(!p) return NULL;
        if(o->size) memcpy(M(p,o->size),R(o->data,o->size),o->size);
        w_free(m,o->data);o->data=p;o->list.capacity=cap;
    }
    Command *out=(Command *)M(o->data+o->size,bytes);
    c.bytes=(UINT)bytes;*out=c;o->size+=bytes;
    u8 *data=(u8 *)(out+1);
    if(n) memcpy(data,R(x,n),n);
    if(z) memcpy(data+n,R(y,z),z);
    if(box) memcpy(data+n+z,R(c.f,box),box);
    return out;
}
static int resource_ptr(Machine *m,ID3D12Resource **p)
{
    if(!*p) return 1; /* NULL means any resource in UAV and aliasing barriers. */
    *p=RES(*p);
    return *p!=NULL;
}
static int translate_barriers(Machine *m,UINT n,const D3D12_RESOURCE_BARRIER *p,
                              D3D12_RESOURCE_BARRIER *out)
{
    for(UINT i=0;i<n;i++){
        D3D12_RESOURCE_BARRIER d=p[i];
        switch(d.Type){
        case D3D12_RESOURCE_BARRIER_TYPE_TRANSITION:{
            D3D12_RESOURCE_TRANSITION_BARRIER *t=&d.Transition;
            Object *r=d12_find(m,(u64)t->pResource,RESOURCE);
            if(!r) return 0;
            if(t->Subresource!=UINT_MAX && t->Subresource>=r->res.subs) return 0;
            if(!out && !(d.Flags&D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY)){
                D3D12_RESOURCE_STATES *s=states(m,&r->res);
                if(t->Subresource==UINT_MAX) for(UINT j=0;j<r->res.subs;j++) s[j]=t->StateAfter;
                else s[t->Subresource]=t->StateAfter;
            }
            t->pResource=RES(r->va);break;
        }
        case D3D12_RESOURCE_BARRIER_TYPE_ALIASING:
            if(!resource_ptr(m,&d.Aliasing.pResourceBefore) ||
               !resource_ptr(m,&d.Aliasing.pResourceAfter)) return 0;
            break;
        case D3D12_RESOURCE_BARRIER_TYPE_UAV:
            if(!resource_ptr(m,&d.UAV.pResource)) return 0;
            break;
        default:return 0;
        }
        if(out) out[i]=d;
    }
    return 1;
}
static int barriers(Machine *m,ID3D12GraphicsCommandList *l,UINT n,const D3D12_RESOURCE_BARRIER *p)
{
    if(!n || n>LIMIT) return 0;
    if(!l) return translate_barriers(m,n,p,NULL);
    D3D12_RESOURCE_BARRIER local[8],*out=n<=8?local:malloc(sizeof(*out)*n);
    if(!out) return 0;
    int ok=translate_barriers(m,n,p,out);
    if(ok) ID3D12GraphicsCommandList_ResourceBarrier(l,n,out);
    if(out!=local) free(out);
    return ok;
}
static int location(Machine *m,D3D12_TEXTURE_COPY_LOCATION *loc)
{
    Object *o=d12_find(m,(u64)loc->pResource,RESOURCE);
    if(!o) return 0;
    Resource *r=&o->res;
    if(loc->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX){
        if(r->desc.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER || loc->SubresourceIndex>=r->subs) return 0;
    }else if(loc->Type==D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT){
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT *fp=&loc->PlacedFootprint;
        D3D12_SUBRESOURCE_FOOTPRINT *f=&fp->Footprint;
        if(r->desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || fp->Offset>=r->desc.Width ||
           !f->Width || !f->Height || !f->Depth || !f->RowPitch) return 0;
    }else return 0;
    loc->pResource=RES(o->va);
    return loc->pResource!=NULL;
}
static int buffer_range(Machine *m,u64 va,u64 off,u64 bytes)
{
    Object *o=d12_find(m,va,RESOURCE);
    return o && o->res.desc.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER &&
           off<=o->res.desc.Width && bytes<=o->res.desc.Width-off;
}
static int query(Machine *m,ID3D12GraphicsCommandList *l,const Command *p)
{
    Object *o=d12_find(m,p->a,QUERIES);
    ID3D12QueryHeap *heap=HOST(p->a,QUERIES);
    D3D12_QUERY_TYPE type=(D3D12_QUERY_TYPE)p->b;
    UINT i=(UINT)p->c,n=p->op==54?(UINT)p->d:1;
    if(!o || i>o->queries.Count || n>o->queries.Count-i) return 0;
    if(p->op==52) ID3D12GraphicsCommandList_BeginQuery(l,heap,type,i);
    else if(p->op==53) ID3D12GraphicsCommandList_EndQuery(l,heap,type,i);
    else{
        if(p->f%8 || !buffer_range(m,p->e,p->f,n*8ull)) return 0;
        ID3D12GraphicsCommandList_ResolveQueryData(l,heap,type,i,n,RES(p->e),p->f);
    }
    return 1;
}
static int issue(Machine *m,ID3D12GraphicsCommandList *l,const Command *p,u64 bound[2])
{
    const void *data=p+1;
    UINT a=(UINT)p->a,b=(UINT)p->b,c=(UINT)p->c,d=(UINT)p->d;
    ID3D12GraphicsCommandListVtbl const *v=l->lpVtbl;
    switch(p->op){
    case 11:bound[0]=bound[1]=0;v->ClearState(l,HOST(p->a,0));break;
    case 12:v->DrawInstanced(l,a,b,c,d);break;
    case 13:v->DrawIndexedInstanced(l,a,b,c,(INT)d,(UINT)p->e);break;
    case 14:v->Dispatch(l,a,b,c);break;
    case 15:{
        Object *dst=d12_find(m,p->a,RESOURCE),*src=d12_find(m,p->c,RESOURCE);
        if(!dst || !src || dst->res.desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER ||
           src->res.desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER ||
           p->b>dst->res.desc.Width || p->e>dst->res.desc.Width-p->b ||
           p->d>src->res.desc.Width || p->e>src->res.desc.Width-p->d) return 0;
        v->CopyBufferRegion(l,RES(p->a),p->b,RES(p->c),p->d,p->e);break;
    }
    case 16:{
        const D3D12_TEXTURE_COPY_LOCATION *locations=data;
        D3D12_TEXTURE_COPY_LOCATION dst=locations[0],src=locations[1];
        if(!location(m,&dst) || !location(m,&src)) return 0;
        v->CopyTextureRegion(l,&dst,b,c,d,&src,p->f?(const D3D12_BOX *)(locations+2):NULL);break;
    }
    case 17:
        if(!RES(p->a) || !RES(p->b)) return 0;
        v->CopyResource(l,RES(p->a),RES(p->b));break;
    case 19:
        if(!RES(p->a) || !RES(p->c)) return 0;
        v->ResolveSubresource(l,RES(p->a),b,RES(p->c),d,(DXGI_FORMAT)p->e);break;
    case 20:v->IASetPrimitiveTopology(l,(D3D12_PRIMITIVE_TOPOLOGY)a);break;
    case 21:v->RSSetViewports(l,a,data);break;
    case 22:v->RSSetScissorRects(l,a,data);break;
    case 23:v->OMSetBlendFactor(l,p->a?data:NULL);break;
    case 24:v->OMSetStencilRef(l,a);break;
    case 25:{
        Object *o=d12_find(m,p->a,0);
        if(!o || (o->kind!=GRAPHICS && o->kind!=COMPUTE)) return 0;
        v->SetPipelineState(l,HOST(p->a,0));break;
    }
    case 26:return barriers(m,l,a,data);
    case 28:{
        ID3D12DescriptorHeap *heaps[2];
        if(a>2) return 0;
        u64 next[2]={0};
        for(UINT i=0;i<a;i++){
            Object *o=d12_find(m,((const u64 *)data)[i],DESCRIPTORS);
            if(!o || !(o->descriptors.Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) return 0;
            UINT type=o->descriptors.Type;
            if(type>1 || next[type]) return 0;
            next[type]=o->va;
            heaps[i]=HOST(o->va,DESCRIPTORS);
            if(!heaps[i]) return 0;
        }
        memcpy(bound,next,sizeof next);
        v->SetDescriptorHeaps(l,a,heaps);break;
    }
    case 29:case 30:{
        ID3D12RootSignature *root=HOST(p->a,ROOT);
        if(p->a && !root) return 0;
        if(p->op==29) v->SetComputeRootSignature(l,root);
        else v->SetGraphicsRootSignature(l,root);
        break;
    }
    case 31:case 32:{
        D3D12_GPU_DESCRIPTOR_HANDLE h=d12_gpu(m,p->b,bound);
        if(!h.ptr) return 0;
        if(p->op==31) v->SetComputeRootDescriptorTable(l,a,h);
        else v->SetGraphicsRootDescriptorTable(l,a,h);
        break;
    }
    case 33:v->SetComputeRoot32BitConstant(l,a,b,c);break;
    case 34:v->SetGraphicsRoot32BitConstant(l,a,b,c);break;
    case 35:v->SetComputeRoot32BitConstants(l,a,b,data,d);break;
    case 36:v->SetGraphicsRoot32BitConstants(l,a,b,data,d);break;
    case 37:case 38:case 39:case 40:case 41:case 42:{
        u64 va=d12_va(m,p->b);
        if(p->b && !va) return 0;
        if(p->op<=38 && va%D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT) return 0;
        switch(p->op){
        case 37:v->SetComputeRootConstantBufferView(l,a,va);break;
        case 38:v->SetGraphicsRootConstantBufferView(l,a,va);break;
        case 39:v->SetComputeRootShaderResourceView(l,a,va);break;
        case 40:v->SetGraphicsRootShaderResourceView(l,a,va);break;
        case 41:v->SetComputeRootUnorderedAccessView(l,a,va);break;
        case 42:v->SetGraphicsRootUnorderedAccessView(l,a,va);break;
        }
        break;
    }
    case 43:{
        if(!p->a){v->IASetIndexBuffer(l,NULL);break;}
        D3D12_INDEX_BUFFER_VIEW ib=*(const D3D12_INDEX_BUFFER_VIEW *)data;
        ib.BufferLocation=d12_va(m,ib.BufferLocation);
        v->IASetIndexBuffer(l,&ib);break;
    }
    case 44:{
        D3D12_VERTEX_BUFFER_VIEW vb[32]={0};
        if(b>32 || a>32-b) return 0;
        for(UINT i=0;p->c && i<b;i++){
            vb[i]=((const D3D12_VERTEX_BUFFER_VIEW *)data)[i];
            vb[i].BufferLocation=d12_va(m,vb[i].BufferLocation);
        }
        v->IASetVertexBuffers(l,a,b,p->c?vb:NULL);break;
    }
    case 46:{
        D3D12_CPU_DESCRIPTOR_HANDLE rt[8],ds=d12_cpu(m,p->d,3);
        if(a>8 || (p->d && !ds.ptr) || (a && c && !d12_range(m,*(const u64 *)data,2,a))) return 0;
        for(UINT i=0;i<(c && a?1:a);i++){
            rt[i]=d12_cpu(m,((const u64 *)data)[i],2);
            if(!rt[i].ptr) return 0;
        }
        v->OMSetRenderTargets(l,a,a?rt:NULL,(BOOL)c,p->d?&ds:NULL);break;
    }
    case 47:{
        D3D12_CPU_DESCRIPTOR_HANDLE h=d12_cpu(m,p->a,3);
        if(!h.ptr) return 0;
        float depth;memcpy(&depth,&c,4);
        v->ClearDepthStencilView(l,h,(D3D12_CLEAR_FLAGS)b,depth,(UINT8)d,(UINT)p->e,p->e?data:NULL);break;
    }
    case 48:{
        D3D12_CPU_DESCRIPTOR_HANDLE h=d12_cpu(m,p->a,2);
        if(!h.ptr) return 0;
        v->ClearRenderTargetView(l,h,data,c,c?(const RECT *)((const float *)data+4):NULL);break;
    }
    case 49:case 50:{
        D3D12_GPU_DESCRIPTOR_HANDLE gpu=d12_gpu(m,p->a,bound);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu=d12_cpu(m,p->b,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const RECT *rects=(UINT)p->e?(const RECT *)((const u8 *)data+16):NULL;
        if(!gpu.ptr || !cpu.ptr || !RES(p->c)) return 0;
        if(p->op==49) v->ClearUnorderedAccessViewUint(l,gpu,cpu,RES(p->c),data,(UINT)p->e,rects);
        else v->ClearUnorderedAccessViewFloat(l,gpu,cpu,RES(p->c),data,(UINT)p->e,rects);
        break;
    }
    case 51:{
        D3D12_DISCARD_REGION region;
        if(!RES(p->a)) return 0;
        if(p->b){
            region=*(const D3D12_DISCARD_REGION *)data;
            region.pRects=region.NumRects?(const D3D12_RECT *)((const D3D12_DISCARD_REGION *)data+1):NULL;
        }
        v->DiscardResource(l,RES(p->a),p->b?&region:NULL);break;
    }
    case 52:case 53:case 54:return query(m,l,p);
    case 55:
        if(p->a && (p->b%8 || !buffer_range(m,p->a,p->b,8) || c>1)) return 0;
        v->SetPredication(l,RES(p->a),p->b,(D3D12_PREDICATION_OP)c);break;
    case 59:{
        Object *sig=d12_find(m,p->a,INDIRECT);
        if(!sig || p->d%4 || !buffer_range(m,p->c,p->d,b*sig->size) ||
           (p->e && (p->f%4 || !buffer_range(m,p->e,p->f,4)))) return 0;
        v->ExecuteIndirect(l,HOST(p->a,INDIRECT),b,RES(p->c),p->d,RES(p->e),p->f);break;
    }
    default:return 0;
    }
    return 1;
}
int d12_record(Machine *m,Object *o)
{
    ID3D12GraphicsCommandList *l=HOST(o->va,LIST);
    o->list.bound[0]=o->list.bound[1]=0;
    for(u64 i=0;i<o->size;){
        const Command *p=IN12(Command,o->data+i);
        if(p->bytes<sizeof(*p) || p->bytes>o->size-i || !issue(m,l,p,o->list.bound)) return 0;
        i+=p->bytes;
    }
    return !o->list.closed || !o->parent || SUCCEEDED(ID3D12GraphicsCommandList_Close(l));
}
int d12_submitted(Machine *m,Object *o)
{
    if(renderer(m)->deferred[o->slot]){
        ID3D12GraphicsCommandList *l=HOST(o->va,LIST);
        if(FAILED(ID3D12GraphicsCommandList_Reset(l,HOST(o->parent,ALLOC),HOST(o->list.initial,0))) ||
           !d12_record(m,o)) return 0;
        renderer(m)->deferred[o->slot]=0;
    }
    for(u64 i=0;i<o->size;){
        const Command *p=IN12(Command,o->data+i);
        if(p->op==26 && !barriers(m,NULL,(UINT)p->a,(const D3D12_RESOURCE_BARRIER *)(p+1))) return 0;
        i+=p->bytes;
    }
    /* Preserve legacy single-buffer clear submission accounting. */
    State *s=state(m);
    if(!o->list.draws && o->size && IN12(Command,o->data)->op==48 &&
       s->modern.BufferCount==1 && s->modern.SwapEffect==DXGI_SWAP_EFFECT_DISCARD) m->d.draws++;
    m->d.draws+=o->list.draws;
    return 1;
}
u32 d12_list(Machine *m,Object *o,UINT k)
{
    ID3D12GraphicsCommandList *l=HOST(o->va,LIST);
    if(k==8) return o->list.type;
    if(k==9){
        HRESULT hr=ID3D12GraphicsCommandList_Close(l);
        if(SUCCEEDED(hr)) o->list.closed=1;
        return HR(hr);
    }
    if(k==10){
        u64 a=A(1),b=A(2);
        Object *p=d12_find(m,b,0);
        if(!d12_find(m,a,ALLOC) || (b && (!p || (p->kind!=GRAPHICS && p->kind!=COMPUTE)))) return ARG;
        HRESULT hr=ID3D12GraphicsCommandList_Reset(l,HOST(a,ALLOC),HOST(b,0));
        if(SUCCEEDED(hr)){
            renderer(m)->deferred[o->slot]=0;
            d12_replace(m,o,a,b);
            o->list.bound[0]=o->list.bound[1]=0;
            o->parent=a;o->list.initial=b;o->list.closed=o->list.draws=0;o->size=0;
        }
        return HR(hr);
    }
    if(k>=56 && k<=58) return 0;
    Command *p=o->list.closed?NULL:append(m,o,k);
    if(!p && m->pending_fault) return OOM;
    if(!p || !issue(m,l,p,o->list.bound)){
        if(p) o->size-=p->bytes;
        fprintf(stderr,"DX12 invalid command slot %u\n",k);m->cpu.trap=1;return ARG;
    }
    if(k==12 || k==13) o->list.draws++;
    if(k==59){
        Object *sig=d12_find(m,p->a,INDIRECT);
        if(IN12(D3D12_INDIRECT_ARGUMENT_DESC,sig->data)->Type!=D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH)
            o->list.draws++; /* Indirect draw submissions, not a GPU count readback. */
    }
    return 0;
}
