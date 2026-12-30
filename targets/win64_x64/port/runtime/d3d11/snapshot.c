/* Snapshot payload after the usual CPU/image/arena block. Rebuild resources
   first, then views, then bindings. No per-draw journal or idle readback. */
#include "bridge.h"

u64 dx_bytes(Machine *m)
{
    if(!GET(m->d.scratch+80,8)) return 0;
    State *s=dx_state(m);
    u64 total=0;
    if(s->high>LIMIT) return UINT64_MAX;
    for(UINT j=0;j<s->high;j++){
        Obj *o=object(m,s->objects[j]);
        if(!o || !resource(o->kind)) continue;
        UINT n=dx_subs(o);
        if(!n || (o->kind==TEX2 && o->d.t2.SampleDesc.Count>1)) return UINT64_MAX;
        for(UINT i=0;i<n;i++){
            Shape t=dx_shape(o,i);
            if(!t.row) return UINT64_MAX;
            u64 bytes=(u64)t.row*t.rows*t.depth;
            if(total>UINT64_MAX-bytes) return UINT64_MAX;
            total+=bytes;
        }
    }
    return total;
}

static ID3D11Resource *staging(Obj *o)
{
    Desc d=o->d;
    ID3D11Resource *r=NULL;
    void *out=&r;
#define STAGE(kind,field,type) case kind: \
    d.field.Usage=D3D11_USAGE_STAGING;d.field.BindFlags=0;d.field.MiscFlags=0; \
    d.field.CPUAccessFlags=D3D11_CPU_ACCESS_READ; \
    hr=ID3D11Device_Create##type(DEV,&d.field,NULL,out);break
    HRESULT hr;
    switch(o->kind){
    STAGE(BUF,buf,Buffer);
    STAGE(TEX1,t1,Texture1D);
    STAGE(TEX2,t2,Texture2D);
    STAGE(TEX3,t3,Texture3D);
    default:return NULL;
    }
    return SUCCEEDED(hr)?r:NULL;
}

static int store_resource(Machine *m,Obj *o,u8 **data,int load)
{
    UINT n=dx_subs(o);
    if(!n) return 0;
    Shadow *s=&gpu(m)->shadow[o->slot];
    if(load){
        D3D11_SUBRESOURCE_DATA *init=calloc(n,sizeof *init);
        if(!init) return 0;
        for(UINT i=0;i<n;i++){
            Shape t=dx_shape(o,i);
            init[i].pSysMem=*data;init[i].SysMemPitch=t.row;init[i].SysMemSlicePitch=t.row*t.rows;
            *data+=(u64)t.row*t.rows*t.depth;
        }
        int ok=!dx_create(m,o,init);
        free(init);return ok;
    }
    if(s->dirty || !s->data){
        if(!s->stage){
            s->stage=staging(o);
            if(!s->stage) return 0;
            gpu(m)->staging_allocations++;
        }
        if(!s->data){
            s->size=0;
            for(UINT i=0;i<n;i++){
                Shape t=dx_shape(o,i);
                s->size+=(u64)t.row*t.rows*t.depth;
            }
            s->data=malloc(s->size);
            if(!s->data) return 0;
        }
        ID3D11DeviceContext_CopyResource(DC,s->stage,HOST(o->va,0));
        u8 *p=s->data;
        for(UINT i=0;i<n;i++){
            Shape t=dx_shape(o,i);
            D3D11_MAPPED_SUBRESOURCE map;
            if(FAILED(ID3D11DeviceContext_Map(DC,s->stage,i,D3D11_MAP_READ,0,&map))) return 0;
            dx_rows(t,p,&map,0);
            ID3D11DeviceContext_Unmap(DC,s->stage,i);
            p+=(u64)t.row*t.rows*t.depth;
            gpu(m)->readbacks++;
        }
        s->dirty=0;s->packed=0;
    }
    if(!m->reuse_gpu || s->packed!=(uintptr_t)*data) memcpy(*data,s->data,s->size);
    s->packed=(uintptr_t)*data;
    *data+=s->size;
    return 1;
}
static int graph(Machine *m,u8 *bytes,int load)
{
    State *s=dx_state(m);
    for(UINT j=0;j<s->high;j++){
        Obj *o=object(m,s->objects[j]);
        if(o && resource(o->kind) && !store_resource(m,o,&bytes,load)) return 0;
    }
    if(!load) return 1;
    for(UINT j=0;j<s->high;j++){
        Obj *o=object(m,s->objects[j]);
        if(o && o->kind>=SRV && o->kind!=BYTECODE && dx_create(m,o,NULL)) return 0;
    }
    if(!dx_frame(m)) return 0;
    Host *h=gpu(m);
    ID3DDeviceContextState *base=NULL;
    ID3D11DeviceContext1_SwapDeviceContextState(h->ctx,h->guest,&base);
    dx_rebind(m);
    ID3D11DeviceContext1_SwapDeviceContextState(h->ctx,base,NULL);
    DROP(base);return 1;
}
int dx_store(Machine *m,u8 *bytes,int load)
{
    if(load) dx_close(m);
    if(!GET(m->d.scratch+80,8)) return 1;
    if(load && !dx_open(m)) return 0;
    gfx_lock();
    int ok=graph(m,bytes,load);
    gfx_unlock();return ok;
}
