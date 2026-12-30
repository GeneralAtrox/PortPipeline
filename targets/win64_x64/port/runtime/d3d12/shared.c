/* Upload and readback memory the guest maps is guest memory: the host opens a
   heap over it. The GPU then reads what the guest wrote, and the reverse, with
   no copy and no search for changes. Small buffers keep a shadow, see queue.c. */
#include "bridge.h"
#include "space.h"

enum { UNIT=D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT };

static int visible(D3D12_HEAP_TYPE t){return t==D3D12_HEAP_TYPE_UPLOAD || t==D3D12_HEAP_TYPE_READBACK;}
int d12_shared(Machine *m,const Object *o)
{
    return w_space_holds(m,o->kind==HEAP?o->data:o->kind==RESOURCE?o->res.shadow:0);
}
static HRESULT open_heap(Machine *m,u64 a,ID3D12Heap **out)
{
    ID3D12Device3 *dev=NULL;
    TRY(ID3D12Device_QueryInterface(DEV,&IID_ID3D12Device3,(void **)&dev));
    HRESULT hr=ID3D12Device3_OpenExistingHeapFromAddress(dev,(void *)(m->host+a),&IID_ID3D12Heap,(void **)out);
    DROP(dev);return hr;
}
static HRESULT place(Machine *m,Object *o,ID3D12Heap *heap,void **out)
{
    D3D12_RESOURCE_DESC desc=o->res.desc;
    desc.Flags|=D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;
    return ID3D12Device_CreatePlacedResource(DEV,heap,o->res.offset,&desc,
        (D3D12_RESOURCE_STATES)o->value,NULL,&IID_ID3D12Resource,out);
}
/* S_FALSE: not such an object, or the host cannot do it. After a restore the
   memory is already there and only the host objects are made again. */
HRESULT d12_share(Machine *m,Object *o,void **out)
{
    static int refused;
    Resource *r=&o->res;
    int heap=o->kind==HEAP;
    if(!m->vspace || !visible(heap?o->heap.Properties.Type:r->mem.Type)) return S_FALSE;
    /* Preserve the saved backing choice even if a different allocation
       subsequently made the adapter decline new shared heaps. */
    if((refused || renderer(m)->rebuilding) && !d12_shared(m,o)) return S_FALSE;
    if(!heap && r->desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER) return S_FALSE;
    if(!heap && o->parent){
        const Object *p=obj(m,o->parent);
        if(!d12_shared(m,p)) return S_FALSE;
        r->shadow=p->data+r->offset;
        HRESULT hr=place(m,o,HOST(o->parent,HEAP),out);
        if(FAILED(hr)) r->shadow=0;
        return hr;
    }
    u64 size=heap?o->heap.SizeInBytes:r->desc.Width,*at=heap?&o->data:&r->shadow;
    if(size<UNIT || (*at && !d12_shared(m,o))) return S_FALSE;
    int fresh=!*at;
    if(fresh) *at=w_space_map(m,size);
    if(!*at) return S_FALSE;
    ID3D12Heap **slot=heap?(ID3D12Heap **)out:&renderer(m)->backing[o->slot];
    HRESULT hr=open_heap(m,*at,slot);
    if(SUCCEEDED(hr) && !heap){
        hr=place(m,o,*slot,out);
        if(FAILED(hr)){DROP(*slot);*slot=NULL;}
    }
    if(SUCCEEDED(hr)) return S_OK;
    if(!fresh) return hr;
    fprintf(stderr,"W64 no shared buffers on this adapter (%08x)\n",HR(hr));
    w_space_unmap(m,*at);*at=0;refused=1;
    return S_FALSE;
}
/* After the host object is gone. A placed buffer leaves its heap's memory. */
void d12_unshare(Machine *m,Object *o)
{
    Renderer *h=renderer(m);
    DROP(h->backing[o->slot]);h->backing[o->slot]=NULL;
    if(!d12_shared(m,o)) return;
    if(o->kind==HEAP){w_space_unmap(m,o->data);o->data=0;}
    else if(!o->parent) w_space_unmap(m,o->res.shadow);
}
