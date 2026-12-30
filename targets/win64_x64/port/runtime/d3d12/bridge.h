/* Guest records contain only Win64 values and arena addresses. All host
   objects, GPU addresses and mapped pointers stay in Renderer or on stack. */
#pragma once
#include "present.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include "w64.h"
#pragma comment(lib,"dxguid.lib")

enum Kind { NONE, FACTORY, ADAPTER, DEVICE, CHAIN, BYTECODE, QUEUE, ALLOC, FENCE,
            HEAP, DESCRIPTORS, ROOT, RESOURCE, GRAPHICS, COMPUTE, LIST,
            INDIRECT, DESERIALIZER, LEGACY, QUERIES, OUTPUT };
enum { LIMIT=65536, SLOTS=128, BUFFERS=16 };
#define HR(x) ((u32)(x))
#define ARG HR(E_INVALIDARG)
#define NOFACE HR(E_NOINTERFACE)
#define UNSUPPORTED HR(E_NOTIMPL)
#define OOM HR(E_OUTOFMEMORY)
#define IN12(T,p) ((p)?(const T *)R((u64)(p),sizeof(T)):NULL)
#define OUT12(T,p) ((p)?(T *)M((u64)(p),sizeof(T)):NULL)
#define ARRAY12(T,p,n) ((p)?(const T *)R((u64)(p),sizeof(T)*(u64)(n)):NULL)
#define DROP(x) do { if(x) IUnknown_Release((IUnknown *)(x)); } while(0)
#define TRY(x) do { HRESULT result_=(x);if(FAILED(result_)) return result_; } while(0)
#define HOST(a,k) d12_ptr(m,(u64)(a),k)
#define DEV (renderer(m)->dev)
#define RES(a) ((ID3D12Resource *)HOST(a,RESOURCE))

typedef struct Resource {
    D3D12_RESOURCE_DESC desc;
    D3D12_HEAP_PROPERTIES mem;
    D3D12_HEAP_FLAGS flags;
    D3D12_CLEAR_VALUE clear;
    UINT optimized,subs,maps;
    u64 offset,states,size,shadow;
} Resource;
typedef struct Object {
    u64 vtable,va,parent,data,size,value,pending;
    UINT kind,slot,refs,serial;
    union {
        u64 versions[2];
        Resource res;
        D3D12_COMMAND_QUEUE_DESC queue;
        D3D12_HEAP_DESC heap;
        D3D12_DESCRIPTOR_HEAP_DESC descriptors;
        D3D12_QUERY_HEAP_DESC queries;
        struct { UINT type,closed,draws,flags;u64 initial,capacity,bound[2]; } list;
    };
} Object;
typedef struct State {
    u64 table,one[CHAIN+1],back[BUFFERS],window;
    DXGI_SWAP_CHAIN_DESC desc;
    DXGI_SWAP_CHAIN_DESC1 modern;
    UINT level,high,serial,index,submitted,latency;
    u64 objects[LIMIT];
} State;
typedef struct Upload {
    u8 *mirror,*marked;
    void **pages;
    u32 *pending,used;
} Upload;
enum { FLIGHTS=3 };
typedef struct Flight {
    ID3D12CommandAllocator *alloc;
    ID3D12GraphicsCommandList *cmd;
    ID3D12Resource *frame;
    ID3D11Texture2D *shared;
    ID3D12Fence *sync;
    ID3D11Fence *done;
    u64 ticket;
} Flight;
typedef struct Recording {
    volatile long busy;
    UINT next;
    u64 allocator,pso;
} Recording;
typedef struct Renderer {
    IDXGIAdapter1 *adapter;
    ID3D12Device *dev;
    ID3D12CommandQueue *queue;
    ID3D12CommandAllocator *alloc;
    ID3D12GraphicsCommandList *cmd;
    ID3D12Fence *sync;
    u64 ticket;
    ID3D12Resource *frame,*stage;
    ID3D11Texture2D *shared;
    Flight ring[FLIGHTS];
    UINT cursor,rebuilding;
    ID3D11DeviceContext4 *ctx;
    UINT next;
    Upload *uploaded[LIMIT];
    u8 deferred[LIMIT];
    Recording recording[LIMIT];
    u64 inspected,copied;
    ID3D12Heap *backing[LIMIT];
    IUnknown *ptr[LIMIT];
} Renderer;
static inline State *state(Machine *m){return OUT12(State,GET(m->d.scratch+88,8));}
static inline Renderer *renderer(Machine *m){return (Renderer *)m->gpu;}
static inline Object *obj(Machine *m,u64 a){return OUT12(Object,a);}
/* A lookup reads one directory word. Mapping the entire State as
   writable here would walk 129 page permissions per reference whenever
   a worker stack has guard pages. The directory is frozen during grants. */
static inline u64 d12_slot(Machine *m,UINT i)
{
    u64 base=GET(m->d.scratch+88,8);
    return base && i<LIMIT?GET(base+offsetof(State,objects)+8ull*i,8):0;
}
static inline Object *at(Machine *m,UINT i){return obj(m,d12_slot(m,i));}
static inline u64 hold(Machine *m,u64 a){if(a) obj(m,a)->refs++;return a;}
static inline D3D12_RESOURCE_STATES *states(Machine *m,Resource *r){
    return (D3D12_RESOURCE_STATES *)M(r->states,sizeof(UINT)*r->subs);
}
Object *d12_find(Machine *,u64,UINT);
void *d12_ptr(Machine *,u64,UINT);
Object *d12_new(Machine *,UINT);
UINT d12_drop(Machine *,u64);
u32 d12_query(Machine *,Object *,u64,u64);
u32 d12_single(Machine *,UINT,u64,u64);
u32 d12_finish(Machine *,Object *,u64,u64);
HRESULT d12_build(Machine *,Object *);
u64 d12_device(Machine *,UINT);
u32 d12_deserialize(Machine *,int);
u64 d12_description(Machine *,Object *,UINT);
u32 d12_serialize(Machine *,int);
HRESULT d12_pipeline(Machine *,Object *,u64,void **);
void d12_free_pipeline(Machine *,Object *);
u64 d12_resource(Machine *,Object *,UINT);
int d12_mirror(Machine *,Object *,const u8 *);
int d12_flush(Machine *,int);
void d12_pending(Machine *,int);
/* A buffer or heap whose bytes are guest memory, see shared.c. */
int d12_shared(Machine *,const Object *);
HRESULT d12_share(Machine *,Object *,void **);
void d12_unshare(Machine *,Object *);
u64 d12_handle(Object *,int);
u64 d12_va(Machine *,u64);
D3D12_CPU_DESCRIPTOR_HANDLE d12_cpu(Machine *,u64,UINT);
int d12_range(Machine *,u64,UINT,UINT);
D3D12_GPU_DESCRIPTOR_HANDLE d12_gpu(Machine *,u64,const u64 [2]);
u32 d12_descriptor(Machine *,UINT);
void d12_free_views(Machine *,Object *);
int d12_views(Machine *,Object *);
u32 d12_list(Machine *,Object *,UINT);
int d12_parallel(Machine *);
void d12_publish(Machine *);
void d12_replace(Machine *,Object *,u64,u64);
int d12_submitted(Machine *,Object *);
int d12_record(Machine *,Object *);
u64 d12_queue(Machine *,Object *,UINT);
void d12_free_events(Machine *,Object *);
u64 d12_fence(Machine *,Object *,UINT);
u64 d12_gi(Machine *,Object *,UINT);
HRESULT d12_open(Machine *);
HRESULT d12_init(Machine *,UINT);
HRESULT d12_wait(Machine *,ID3D12CommandQueue *);
HRESULT d12_begin(Machine *);
HRESULT d12_end(Machine *,ID3D12CommandQueue *);
HRESULT d12_drain(Machine *);
void d12_close_frames(Renderer *);
void d12_barrier(ID3D12GraphicsCommandList *,ID3D12Resource *,UINT,D3D12_RESOURCE_STATES,D3D12_RESOURCE_STATES);
HRESULT d12_buffer(Machine *,u64,int,ID3D12Resource **);
HRESULT d12_frame(Machine *);
int d12_capture(Machine *);
int d12_store(Machine *,u8 *,int);
u64 d12_size(Machine *);
u32 d12_new_output(Machine *,Object *,u64);
u64 d12_output(Machine *,Object *,UINT);
void d12_debug_layer(void);
void d12_debug_log(Machine *);
