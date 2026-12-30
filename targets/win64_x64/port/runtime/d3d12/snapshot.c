/* F6 uses packed GPU payloads after the ordinary machine snapshot. Rows
   retain the device copy pitch. Host addresses never enter the saved data. */
#include "bridge.h"

HRESULT d12_drain(Machine *m)
{
    State *s=state(m);
    Renderer *h=renderer(m);
    if(!s || !h->sync) return S_OK;
    for(UINT i=0;i<s->high;i++){
        Object *o=obj(m,s->objects[i]);
        if(o && o->kind==QUEUE && h->ptr[i]) TRY(d12_wait(m,HOST(o->va,QUEUE)));
    }
    for(UINT i=0;i<FLIGHTS;i++){
        Flight *f=h->ring+i;
        if(f->ticket && ID3D12Fence_GetCompletedValue(f->sync)<f->ticket)
            TRY(ID3D12Fence_SetEventOnCompletion(f->sync,f->ticket,NULL));
    }
    return ID3D12Device_GetDeviceRemovedReason(DEV);
}
static HRESULT idle(Machine *m)
{
    State *s=state(m);
    TRY(d12_drain(m));
    for(UINT i=0;i<s->high;i++){
        Object *o=obj(m,s->objects[i]);
        if(o && o->kind==FENCE) d12_fence(m,o,8);
    }
    return S_OK;
}
static HRESULT capture(Machine *m)
{
    State *s=state(m);
    Renderer *h=renderer(m);
    if(!s || !h || !h->dev) return S_OK;
    TRY(idle(m));
    d12_pending(m,0);
    /* On restore the CPU frame is already authoritative until next Present. */
    if(!s->submitted || !h->frame) return S_OK;
    D3D12_RESOURCE_DESC d;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    ID3D12Resource_GetDesc(h->frame,&d);
    u64 size;
    ID3D12Device_GetCopyableFootprints(DEV,&d,0,1,0,&fp,NULL,NULL,&size);
    if(!h->stage) TRY(d12_buffer(m,size,0,&h->stage));
    TRY(d12_begin(m));
    D3D12_TEXTURE_COPY_LOCATION src={0},dst={0};
    src.pResource=h->frame;dst.pResource=h->stage;
    dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=fp;
    ID3D12GraphicsCommandList_CopyTextureRegion(h->cmd,&dst,0,0,0,&src,NULL);
    TRY(d12_end(m,h->queue));
    u8 *map=NULL;
    TRY(ID3D12Resource_Map(h->stage,0,NULL,(void **)&map));
    u32 *out=(u32 *)M(m->d.framebuffer,4*d.Width*d.Height);
    for(UINT y=0;y<d.Height;y++){
        u32 *row=(u32 *)(map+fp.Offset+(u64)y*fp.Footprint.RowPitch);
        for(UINT x=0;x<d.Width;x++){
            u32 v=row[x];
            if(d.Format==24) v=0xff000000u|((v&1020)<<14)|((v>>4)&0xff00)|((v>>22)&255);
            *out++=d.Format==28 || d.Format==29?
                (v&0xff00ff00u)|((v&255)<<16)|((v>>16)&255):v;
        }
    }
    D3D12_RANGE empty={0,0};
    ID3D12Resource_Unmap(h->stage,0,&empty);return S_OK;
}
int d12_capture(Machine *m){return SUCCEEDED(capture(m));}
u64 d12_size(Machine *m)
{
    State *s=state(m);
    if(!s) return 0;
    u64 size=0;
    for(UINT i=0;i<s->high;i++){
        Object *o=obj(m,s->objects[i]);
        if(o && o->kind==RESOURCE && !d12_shared(m,o)){
            if(size>UINT64_MAX-o->res.size) return UINT64_MAX;
            size+=o->res.size;
        }
    }
    return size;
}

static HRESULT bytes(ID3D12Resource *p,u8 *buf,u64 n,int load)
{
    D3D12_RANGE empty={0,0};
    void *map=NULL;
    TRY(ID3D12Resource_Map(p,0,load?&empty:NULL,&map));
    if(load) memcpy(map,buf,n);else memcpy(buf,map,n);
    ID3D12Resource_Unmap(p,0,load?NULL:&empty);return S_OK;
}
static HRESULT copy(Machine *m,Object *o,ID3D12Resource *stage,int load)
{
    Renderer *h=renderer(m);
    Resource *r=&o->res;
    ID3D12Resource *p=RES(o->va);
    D3D12_RESOURCE_STATES *current=states(m,r);
    D3D12_RESOURCE_STATES mode=load?D3D12_RESOURCE_STATE_COPY_DEST:D3D12_RESOURCE_STATE_COPY_SOURCE;
    TRY(d12_begin(m));
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT *layout=NULL;
    if(r->desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER){
        layout=malloc(r->subs*sizeof(*layout));
        if(!layout){ID3D12GraphicsCommandList_Close(h->cmd);return E_OUTOFMEMORY;}
        ID3D12Device_GetCopyableFootprints(DEV,&r->desc,0,r->subs,0,layout,NULL,NULL,NULL);
    }
    for(UINT j=0;j<r->subs;j++){
        d12_barrier(h->cmd,p,j,load?(D3D12_RESOURCE_STATES)o->value:current[j],mode);
        if(r->desc.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER){
            ID3D12GraphicsCommandList_CopyBufferRegion(h->cmd,load?p:stage,0,load?stage:p,0,r->desc.Width);
        }else{
            D3D12_TEXTURE_COPY_LOCATION tex={0},linear={0};
            tex.pResource=p;tex.SubresourceIndex=j;
            linear.pResource=stage;linear.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            linear.PlacedFootprint=layout[j];
            ID3D12GraphicsCommandList_CopyTextureRegion(h->cmd,load?&tex:&linear,0,0,0,load?&linear:&tex,NULL);
        }
        d12_barrier(h->cmd,p,j,mode,current[j]);
    }
    free(layout);return d12_end(m,h->queue);
}
static HRESULT transfer(Machine *m,Object *o,u8 *buf,int load)
{
    Resource *r=&o->res;
    if(r->desc.SampleDesc.Count!=1) return E_NOTIMPL;
    if(r->mem.Type==D3D12_HEAP_TYPE_UPLOAD || r->mem.Type==D3D12_HEAP_TYPE_READBACK)
        return bytes(RES(o->va),buf,r->size,load);
    ID3D12Resource *stage=NULL;
    TRY(d12_buffer(m,r->size,load,&stage));
    HRESULT hr=load?bytes(stage,buf,r->size,1):S_OK;
    if(SUCCEEDED(hr)) hr=copy(m,o,stage,load);
    if(SUCCEEDED(hr) && !load) hr=bytes(stage,buf,r->size,0);
    DROP(stage);return hr;
}
static int rebuild(Machine *m)
{
    State *s=state(m);
    if(FAILED(d12_open(m))) return 0;
    if(!s || !s->level) return 1;
    if(FAILED(d12_init(m,s->level))) return 0;
    renderer(m)->rebuilding=1;
    /* Dependency order, independent of reused slot numbers. */
    static const UINT order[]={QUEUE,ALLOC,FENCE,HEAP,DESCRIPTORS,ROOT,RESOURCE,GRAPHICS,COMPUTE,INDIRECT,QUERIES};
    for(UINT k=0;k<ARRAYSIZE(order);k++) for(UINT i=0;i<s->high;i++){
        Object *o=obj(m,s->objects[i]);
        if(o && o->kind==order[k] && FAILED(d12_build(m,o))) return 0;
    }
    renderer(m)->rebuilding=0;
    return 1;
}
int d12_store(Machine *m,u8 *buf,int load)
{
    State *s=state(m);
    if(load && !rebuild(m)) return 0;
    if(!s || !s->level) return 1;
    for(UINT i=0;i<s->high;i++){
        Object *o=obj(m,s->objects[i]);
        if(!o || o->kind!=RESOURCE || d12_shared(m,o)) continue;
        if(FAILED(transfer(m,o,buf,load))) return 0;
        if(load && o->res.maps && o->res.mem.Type==D3D12_HEAP_TYPE_UPLOAD && !d12_mirror(m,o,buf)) return 0;
        buf+=o->res.size;
    }
    if(load){
        for(UINT i=0;i<s->high;i++){
            Object *o=obj(m,s->objects[i]);
            if(o && o->kind==DESCRIPTORS && !d12_views(m,o)) return 0;
        }
        /* A submitted list may refer to resources the guest has since
           released. Re-record closed lists only if actually submitted again.
           Close them first so an open list can use the same allocator. */
        for(int closed=1;closed>=0;closed--) for(UINT i=0;i<s->high;i++){
            Object *o=obj(m,s->objects[i]);
            if(!o || o->kind!=LIST || o->list.closed!=(UINT)closed) continue;
            if(FAILED(d12_build(m,o))) return 0;
            if(closed && o->parent){
                ID3D12GraphicsCommandList *l=HOST(o->va,LIST);
                if(FAILED(ID3D12GraphicsCommandList_Close(l))) return 0;
                renderer(m)->deferred[i]=1;
            }else if(!closed && !d12_record(m,o)) return 0;
        }
    }
    return 1;
}
