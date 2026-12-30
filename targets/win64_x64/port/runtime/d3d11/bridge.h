/* Guest addresses and creation records survive snapshots. COM pointers live
   exclusively in the host table. One shared token per method slot. */
#pragma once
#include "present.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include "w64.h"
#pragma comment(lib,"dxguid.lib")
#pragma comment(lib,"d3dcompiler.lib")

enum Kind {
    NONE, FACTORY, ADAPTER, OUTPUT, DXDEV, DEVICE, CTX, CHAIN,
    BUF, TEX1, TEX2, TEX3, SRV, UAV, RTV, DSV, LAYOUT,
    VS, GS, PS, HS, DS, CS, BLEND, DEPTH, RASTER, SAMPLER, QUERY, BYTECODE,
    BLEND1, RASTER1
};
enum { LIMIT=65536, SLOTS=134, STAGES=6, CB=14, SRVS=128, SAMPS=16, UAVS=64 };
#define TOKEN (PROC64+0x30000)
#define HR(x) ((u32)(x))
#define INVALID HR(E_INVALIDARG)
#define UNSUPPORTED HR(E_NOTIMPL)
#define OOM HR(E_OUTOFMEMORY)
#define FAILDX HR(E_FAIL)
#define DX_IN(T,p) ((p)?(const T *)R((p),sizeof(T)):NULL)
#define DX_OUT(T,p) ((p)?(T *)M((p),sizeof(T)):NULL)
#define HOST(a,k) dx_host(m,a,k)
#define DROP(x) do { if(x) IUnknown_Release((IUnknown *)(x)); } while(0)
#define DEV g_gfx.dev
#define DC g_gfx.ctx

typedef union Desc {
    D3D11_BUFFER_DESC buf;
    D3D11_TEXTURE1D_DESC t1;
    D3D11_TEXTURE2D_DESC t2;
    D3D11_TEXTURE3D_DESC t3;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv;
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav;
    D3D11_RENDER_TARGET_VIEW_DESC rtv;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsv;
    D3D11_BLEND_DESC blend;
    D3D11_DEPTH_STENCIL_DESC depth;
    D3D11_RASTERIZER_DESC raster;
    D3D11_SAMPLER_DESC sampler;
    D3D11_QUERY_DESC query;
    D3D11_BLEND_DESC1 blend1;
    D3D11_RASTERIZER_DESC1 raster1;
} Desc;
typedef struct Obj {
    u64 vtable,va,parent,bytes,length,layout;
    u32 kind,refs,slot,count,priority;
    Desc d;
} Obj;
typedef struct Stage {
    u64 shader,cb[CB],srv[SRVS],sampler[SAMPS];
    UINT first[CB],size[CB];
} Stage;
typedef struct Pipeline {
    Stage stage[STAGES];
    u64 layout,vb[32],ib,rt[8],ds,blend,depth,raster,cs[UAVS],om[UAVS];
    UINT strides[32],offsets[32],index_offset,index_format,topology,mask,stencil,nrt,nvp,nrect;
    FLOAT factors[4];
    D3D11_VIEWPORT vp[16];
    D3D11_RECT rect[16];
} Pipeline;
typedef struct Mapping {
    u64 resource,shadow;
    u32 sub,type;
} Mapping;
typedef struct State {
    u64 vtable,single[CHAIN+1],back,window;
    u32 level,flags,latency,high;
    INT priority;
    DXGI_SWAP_CHAIN_DESC chain;
    DXGI_SWAP_CHAIN_DESC1 modern;
    Mapping maps[64];
    Pipeline pipe;
    u64 objects[LIMIT];
} State;
typedef struct Shadow {
    ID3D11Resource *stage;
    u8 *data;
    u64 size;
    uintptr_t packed;
    int dirty;
} Shadow;
typedef struct Host {
    ID3D11Device1 *dev;
    ID3D11DeviceContext1 *ctx;
    ID3DDeviceContextState *guest;
    IDXGIAdapter *adapter;
    IDXGIOutput *output;
    ID3D11Texture2D *frame,*stage;
    u32 free_slot,readbacks,staging_allocations;
    int frame_dirty,back_matches;
    UINT cb_valid[STAGES],sampler_valid[STAGES];
    Shadow shadow[LIMIT];
    IUnknown *ptr[LIMIT];
} Host;
typedef struct Shape { UINT row,rows,depth; } Shape;

static inline State *dx_state(Machine *m){return (State *)M(GET(m->d.scratch+80,8),sizeof(State));}
static inline Obj *object(Machine *m,u64 va){return va?(Obj *)M(va,sizeof(Obj)):NULL;}
static inline int resource(u32 k){return k>=BUF && k<=TEX3;}
static inline Host *gpu(Machine *m){return (Host *)m->gpu;}
Obj *dx_find(Machine *,u64);
void *dx_host(Machine *,u64,u32);
Obj *dx_new(Machine *,u32);
u32 dx_drop(Machine *,u64);
void dx_bind(Machine *,u64 *,u64);
u32 dx_give(Machine *,u64,u64);
u32 dx_single(Machine *,u32,u64);
u32 dx_interface(Machine *,u32,u64,u64);
u32 dx_query(Machine *,Obj *,u64,u64);
u32 dx_device(Machine *,UINT);
u32 dx_child(Machine *,Obj *,UINT);
u32 dx_create(Machine *,Obj *,const D3D11_SUBRESOURCE_DATA *);
u32 dx_context(Machine *,UINT);
int dx_unchanged(Machine *,UINT);
u32 dx_bindings(Machine *,UINT);
void dx_rebind(Machine *);
u32 dx_gi(Machine *,Obj *,UINT);
u32 dx_chain(Machine *,u64,u64,u64,u64);
u32 dx_swap(Machine *,UINT);
u32 dx_compile(Machine *);
u32 dx_transfer(Machine *,UINT);
u32 dx_map(Machine *,UINT);
UINT dx_subs(Obj *);
Shape dx_shape(Obj *,UINT);
void dx_rows(Shape,u8 *,D3D11_MAPPED_SUBRESOURCE *,int);
int dx_store(Machine *,u8 *,int);
u64 dx_bytes(Machine *);
int dx_capture(Machine *);
int dx_open(Machine *);
void dx_close(Machine *);
int dx_frame(Machine *);

void dx_forget(Shadow *);
void dx_dirty(Machine *,u64);
void dx_outputs(Machine *,int);
void dx_seed(Machine *,Obj *,const D3D11_SUBRESOURCE_DATA *);
void dx_upload(Machine *,Obj *,UINT,const D3D11_BOX *,Shape,const void *,UINT,UINT);
void dx_copy_shadow(Machine *,u64,u64);
