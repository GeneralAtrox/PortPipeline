/* Synthetic handle spaces. The slot selects a heap or buffer, the low
   forty bits preserve D3D12 byte arithmetic including interior GPU VAs. */
#include "bridge.h"
#define CPU_BASE (1ull<<56)
#define GPU_BASE (2ull<<56)
#define VA_BASE  (3ull<<56)
#define OFFSET ((1ull<<40)-1)
typedef struct View {
    UINT method,serial,counter_serial,explicit_desc;
    u64 resource,counter;
    union {
        D3D12_CONSTANT_BUFFER_VIEW_DESC cb;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv;
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav;
        D3D12_RENDER_TARGET_VIEW_DESC rt;
        D3D12_DEPTH_STENCIL_VIEW_DESC ds;
        D3D12_SAMPLER_DESC sampler;
    };
} View;
u64 d12_handle(Object *o,int gpu)
{
    u64 base=(u64)o->slot<<40;
    if(o->kind==RESOURCE) return o->res.desc.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER?VA_BASE+base:0;
    if(gpu && !(o->descriptors.Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) return 0;
    return (gpu?GPU_BASE:CPU_BASE)+base;
}
static Object *lookup(Machine *m,u64 a,u64 tag,UINT kind)
{
    if((a>>56)!=(tag>>56)) return NULL;
    Object *o=at(m,(UINT)((a>>40)&65535));
    return o && o->kind==kind?o:NULL;
}
u64 d12_va(Machine *m,u64 a)
{
    if(!a) return 0;
    Object *o=lookup(m,a,VA_BASE,RESOURCE);
    if(!o || o->res.desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || (a&OFFSET)>=o->res.desc.Width) return 0;
    return ID3D12Resource_GetGPUVirtualAddress(RES(o->va))+(a&OFFSET);
}
static Object *heap(Machine *m,u64 a,u64 tag,UINT type,UINT *index)
{
    Object *o=lookup(m,a,tag,DESCRIPTORS);
    if(!o || (UINT)o->descriptors.Type!=type) return NULL;
    UINT stride=ID3D12Device_GetDescriptorHandleIncrementSize(DEV,o->descriptors.Type);
    if(!stride || (a&OFFSET)%stride || (a&OFFSET)/stride>=o->descriptors.NumDescriptors) return NULL;
    *index=(UINT)((a&OFFSET)/stride);
    return o;
}
D3D12_CPU_DESCRIPTOR_HANDLE d12_cpu(Machine *m,u64 a,UINT type)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h={0};
    UINT i;
    Object *o=heap(m,a,CPU_BASE,type,&i);
    if(o){
        ID3D12DescriptorHeap *p=HOST(o->va,DESCRIPTORS);
        ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(p,&h);
        h.ptr+=a&OFFSET;
    }
    return h;
}
int d12_range(Machine *m,u64 a,UINT type,UINT count)
{
    UINT index;
    Object *o=heap(m,a,CPU_BASE,type,&index);
    return o && count<=o->descriptors.NumDescriptors-index;
}
D3D12_GPU_DESCRIPTOR_HANDLE d12_gpu(Machine *m,u64 a,const u64 bound[2])
{
    D3D12_GPU_DESCRIPTOR_HANDLE h={0};
    UINT i;
    Object *o=heap(m,a,GPU_BASE,0,&i);
    if(!o) o=heap(m,a,GPU_BASE,1,&i);
    if(o && bound[o->descriptors.Type]==o->va && (o->descriptors.Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)){
        ID3D12DescriptorHeap *p=HOST(o->va,DESCRIPTORS);
        ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(p,&h);
        h.ptr+=a&OFFSET;
    }
    return h;
}

static int create(Machine *m,const View *v,D3D12_CPU_DESCRIPTOR_HANDLE h)
{
    Object *r=d12_find(m,v->resource,RESOURCE),*c=d12_find(m,v->counter,RESOURCE);
    if(!h.ptr || (v->resource && (!r || r->serial!=v->serial)) ||
       (v->counter && (!c || c->serial!=v->counter_serial))) return 0;
    ID3D12Resource *p=RES(v->resource);
    switch(v->method){
    case 17:{
        D3D12_CONSTANT_BUFFER_VIEW_DESC cb=v->cb;
        cb.BufferLocation=d12_va(m,cb.BufferLocation);
        if(v->cb.BufferLocation && (!cb.BufferLocation || !r ||
           cb.SizeInBytes>r->res.desc.Width-(v->cb.BufferLocation&OFFSET))) return 0;
        ID3D12Device_CreateConstantBufferView(DEV,v->explicit_desc?&cb:NULL,h);break;
    }
    case 18:{
        D3D12_SHADER_RESOURCE_VIEW_DESC d=v->srv;
        if(d.ViewDimension==D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE)
            d.RaytracingAccelerationStructure.Location=d12_va(m,d.RaytracingAccelerationStructure.Location);
        ID3D12Device_CreateShaderResourceView(DEV,p,v->explicit_desc?&d:NULL,h);break;
    }
    case 19:ID3D12Device_CreateUnorderedAccessView(DEV,p,RES(v->counter),v->explicit_desc?&v->uav:NULL,h);break;
    case 20:ID3D12Device_CreateRenderTargetView(DEV,p,v->explicit_desc?&v->rt:NULL,h);break;
    case 21:ID3D12Device_CreateDepthStencilView(DEV,p,v->explicit_desc?&v->ds:NULL,h);break;
    case 22:ID3D12Device_CreateSampler(DEV,&v->sampler,h);break;
    default:return 0;
    }
    return 1;
}
static u64 *slot_of(Machine *m,u64 a,UINT type)
{
    UINT i;
    Object *o=heap(m,a,CPU_BASE,type,&i);
    return o?OUT12(u64,o->data+8ull*i):NULL;
}
static View *view(Machine *m,u64 *slot)
{
    if(!slot) return NULL;
    if(!*slot) *slot=w_alloc(m,sizeof(View));
    return OUT12(View,*slot);
}
void d12_free_views(Machine *m,Object *o)
{
    if(o->data) for(UINT i=0;i<o->descriptors.NumDescriptors;i++) w_free(m,GET(o->data+8ull*i,8));
}
int d12_views(Machine *m,Object *o)
{
    UINT type=o->descriptors.Type,stride=ID3D12Device_GetDescriptorHandleIncrementSize(DEV,o->descriptors.Type);
    for(UINT i=0;i<o->descriptors.NumDescriptors;i++){
        u64 a=d12_handle(o,0)+(u64)i*stride;
        const View *v=IN12(View,GET(o->data+8ull*i,8));
        /* Releasing a resource can leave an unused, stale descriptor. */
        if(v) create(m,v,d12_cpu(m,a,type));
    }
    return 1;
}
typedef struct Ranges {const u64 *base;const UINT *sizes;UINT n,index,offset;} Ranges;
static u64 next(Ranges *r,UINT stride)
{
    while(r->index<r->n){
        if(r->offset<(r->sizes?r->sizes[r->index]:1))
            return r->base[r->index]+(u64)stride*r->offset++;
        r->index++;r->offset=0;
    }
    return 0;
}
static int copy(Machine *m,UINT k)
{
    UINT n=U(1),type=k==23?U(7):U(4);
    if(type>=4) return 0;
    UINT stride=ID3D12Device_GetDescriptorHandleIncrementSize(DEV,(D3D12_DESCRIPTOR_HEAP_TYPE)type);
    u64 dst=A(2),src=A(3);
    Ranges d={&dst,&n,1,0,0},s={&src,&n,1,0,0};
    if(k==23){
        d.n=n;d.base=ARRAY12(u64,dst,n);d.sizes=ARRAY12(UINT,src,n);
        s.n=U(4);s.base=ARRAY12(u64,A(5),s.n);s.sizes=ARRAY12(UINT,A(6),s.n);
        if(!d.base || !s.base) return 0;
    }
    for(;;){
        u64 a=next(&d,stride),b=next(&s,stride);
        if(!a && !b) return 1;
        u64 *from=slot_of(m,b,type),*to=slot_of(m,a,type);
        if(!from || !to){
            fprintf(stderr,"DX12 descriptor copy outside its heap: %llx from %llx, type %u\n",a,b,type);
            return 0;
        }
        /* A slot nobody has written yet may be copied: it is only heap memory. */
        if(*from){
            View *v=view(m,to);
            if(!v) return 0;
            *v=*OUT12(View,*from);
        }else if(*to) memset(OUT12(View,*to),0,sizeof(View));
        ID3D12Device_CopyDescriptorsSimple(DEV,1,d12_cpu(m,a,type),d12_cpu(m,b,type),(D3D12_DESCRIPTOR_HEAP_TYPE)type);
    }
}
u32 d12_descriptor(Machine *m,UINT k)
{
    if(k>=23){
        if(!copy(m,k)) m->cpu.trap=1;
        return 0;
    }
    static const UINT types[]={0,0,0,2,3,1};
    static const size_t sizes[]={sizeof(D3D12_CONSTANT_BUFFER_VIEW_DESC),sizeof(D3D12_SHADER_RESOURCE_VIEW_DESC),
        sizeof(D3D12_UNORDERED_ACCESS_VIEW_DESC),sizeof(D3D12_RENDER_TARGET_VIEW_DESC),
        sizeof(D3D12_DEPTH_STENCIL_VIEW_DESC),sizeof(D3D12_SAMPLER_DESC)};
    UINT type=types[k-17],i=k==17 || k==22?1:k==19?3:2;
    u64 desc=A(i),a=A(i+1);
    View *v=view(m,slot_of(m,a,type));
    if(!v || (k==22 && !desc)){m->cpu.trap=1;return ARG;}
    memset(v,0,sizeof *v);v->method=k;
    if(i>1) v->resource=A(1);
    if(i==3) v->counter=A(2);
    if(desc){v->explicit_desc=1;memcpy(&v->cb,R(desc,sizes[k-17]),sizes[k-17]);}
    /* A CBV references its buffer by synthetic VA. Retain its generation
       too so a recycled slot cannot rebind a stale view during rewind. */
    if(k==17 && v->cb.BufferLocation){
        Object *buffer=lookup(m,v->cb.BufferLocation,VA_BASE,RESOURCE);
        if(!buffer){m->cpu.trap=1;return ARG;}
        v->resource=buffer->va;
    }
    Object *r=d12_find(m,v->resource,RESOURCE),*c=d12_find(m,v->counter,RESOURCE);
    if(r) v->serial=r->serial;
    if(c) v->counter_serial=c->serial;
    if(!create(m,v,d12_cpu(m,a,type))) m->cpu.trap=1;
    return 0;
}
