/* Host maps are short-lived. The guest can keep an upload/readback pointer
   across submissions, synchronization and F6 restores. */
#include "bridge.h"

static HRESULT transfer(Machine *m,Object *o,D3D12_RANGE range,int upload)
{
    Resource *r=&o->res;
    ID3D12Resource *p=RES(o->va);
    D3D12_RANGE empty={0,0};
    if(range.End==range.Begin) return S_OK;
    if(range.Begin>range.End || range.End>r->desc.Width) return E_INVALIDARG;
    u8 *map=NULL;
    TRY(ID3D12Resource_Map(p,0,upload?&empty:&range,(void **)&map));
    u64 n=range.End-range.Begin;
    if(upload){
        const u8 *src=R(r->shadow+range.Begin,n);
        memcpy(map+range.Begin,src,n);
        Upload *u=renderer(m)->uploaded[o->slot];
        if(u) memcpy(u->mirror+range.Begin,src,n);
        renderer(m)->copied+=n;
    }
    else memcpy(M(r->shadow+range.Begin,n),map+range.Begin,n);
    ID3D12Resource_Unmap(p,0,upload?&range:&empty);
    return S_OK;
}
/* All guest threads run on the scheduler thread. Reset whole private
   pages atomically and leave shared allocator edges watched for their
   neighbours. F6 owns a second sparse set until it commits its stage. */
static void remember(Machine *m,u64 addr)
{
    WWatch *w=m->watch;
    u32 page=(u32)((addr-(u64)m->ram)>>12);
    if(!w || !w->valid || page>=w->count) return;
    if(!w->marked) w->marked=calloc(m->capacity>>12,1);
    if(!w->marked){w->valid=0;return;}
    if(w->marked[page]) return;
    if(w->used==w->limit){
        u32 size=w->limit?2*w->limit:64;
        u32 *list=realloc(w->pending,sizeof(u32)*size);
        if(!list){w->valid=0;return;}
        w->limit=size;w->pending=list;
    }
    w->pending[w->used++]=page;
    w->marked[page]=1;
}
static void mark(Upload *u,u32 page)
{
    if(!u->marked[page]){
        u->marked[page]=1;
        u->pending[u->used++]=page;
    }
}
static void harvest(Machine *m,Upload *u,u64 base,u64 start,u64 end,int reset)
{
    if(end<=start) return;
    ULONG_PTR n=(end-start)>>12;
    ULONG gran=0;
    if(GetWriteWatch(reset?WRITE_WATCH_FLAG_RESET:0,(void *)start,end-start,u->pages,&n,&gran)
       || gran!=4096){
        /* On API failure fall back to the full diff and a fresh F6 stage. */
        if(m->watch) m->watch->valid=0;
        for(u64 p=start;p<end;p+=4096) mark(u,(u32)((p-base)>>12));
        return;
    }
    for(u64 j=0;j<n;j++){
        u64 p=(u64)u->pages[j];
        mark(u,(u32)((p-base)>>12));
        if(reset) remember(m,p);
    }
}
static void collect(Machine *m,Object *o,int reset)
{
    Upload *u=renderer(m)->uploaded[o->slot];
    u64 start=(u64)R(o->res.shadow,1),end=start+o->res.desc.Width;
    u64 base=start&~4095ull,limit=(end+4095)&~4095ull;
    u64 lo=(start+4095)&~4095ull,hi=end&~4095ull;
    if(!reset || hi<=lo) harvest(m,u,base,base,limit,0);
    else{
        harvest(m,u,base,base,lo,0);
        harvest(m,u,base,lo,hi,1);
        harvest(m,u,base,hi,limit,0);
    }
}
void d12_pending(Machine *m,int submit)
{
    /* Take every shared edge before consuming any of them. Guest execution
       is stopped for this entire sweep. Checkpoints retain the pending
       marks without submitting or changing the snapshot's GPU bytes. */
    State *s=state(m);
    Renderer *h=renderer(m);
    for(UINT i=0;i<s->high;i++)
        if(h->uploaded[i]) collect(m,obj(m,s->objects[i]),submit);
}
int d12_mirror(Machine *m,Object *o,const u8 *src)
{
    u64 n=o->res.desc.Width,offset=o->res.shadow&4095;
    u64 count=(n+offset+4095)>>12;
    Upload *u=malloc(sizeof(*u)+count*(sizeof(void *)+sizeof(u32)+1)+n);
    if(!u) return 0;
    renderer(m)->uploaded[o->slot]=u;
    u->pages=(void **)(u+1);
    u->pending=(u32 *)(u->pages+count);
    u->marked=(u8 *)(u->pending+count);
    u->mirror=u->marked+count;
    u->used=0;
    memset(u->marked,0,count);
    memcpy(u->mirror,src,n);
    const u8 *guest=R(o->res.shadow,n);
    /* Restore resets the arena watch. Reconstruct pending GPU writes once. */
    if(guest!=src) for(u64 i=0;i<count;i++){
        u64 lo=i?4096*i-offset:0,hi=min(n,4096*(i+1)-offset);
        if(memcmp(src+lo,guest+lo,hi-lo)) mark(u,(u32)i);
    }
    else{
        collect(m,o,1);
        while(u->used) u->marked[u->pending[--u->used]]=0;
    }
    return 1;
}
static int dirty(Machine *m,Object *o)
{
    Upload *u=renderer(m)->uploaded[o->slot];
    u64 size=o->res.desc.Width,offset=o->res.shadow&4095;
    while(u->used){
        u64 i=u->pending[u->used-1];
        u64 lo=i?4096*i-offset:0,hi=min(size,4096*(i+1)-offset);
        const u8 *src=R(o->res.shadow+lo,hi-lo),*prev=u->mirror+lo;
        if(hi-lo<4096){
            u64 page=(u64)src&~4095ull;
            remember(m,page);
            if(ResetWriteWatch((void *)page,4096) && m->watch) m->watch->valid=0;
        }
        renderer(m)->inspected+=hi-lo;
        if(memcmp(src,prev,hi-lo)){
            u64 first=0,last=hi-lo;
            while(src[first]==prev[first]) first++;
            while(src[last-1]==prev[last-1]) last--;
            D3D12_RANGE range={lo+first,lo+last};
            if(FAILED(transfer(m,o,range,1))) return 0;
        }
        u->marked[i]=0;
        --u->used;
    }
    return 1;
}
int d12_flush(Machine *m,int upload)
{
    State *s=state(m);
    if(upload) d12_pending(m,1);
    for(UINT i=0;i<s->high;i++){
        Object *o=obj(m,s->objects[i]);
        if(!o || o->kind!=RESOURCE || !o->res.maps || d12_shared(m,o)) continue;
        Resource *r=&o->res;
        if((r->mem.Type==D3D12_HEAP_TYPE_READBACK)==upload) continue;
        D3D12_RANGE range={0,r->desc.Width};
        if(upload?!dirty(m,o):FAILED(transfer(m,o,range,0))) return 0;
    }
    return 1;
}
u64 d12_resource(Machine *m,Object *o,UINT k)
{
    Resource *r=&o->res;
    u64 a=A(1),b=A(2);
    switch(k){
    case 8:case 9:{
        if(U(1) || r->desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER ||
           (r->mem.Type!=D3D12_HEAP_TYPE_UPLOAD && r->mem.Type!=D3D12_HEAP_TYPE_READBACK)) return ARG;
        D3D12_RANGE range={0,r->desc.Width};
        if(b) range=*IN12(D3D12_RANGE,b);
        if(range.End>r->desc.Width || range.Begin>range.End) return ARG;
        int upload=r->mem.Type==D3D12_HEAP_TYPE_UPLOAD;
        if(d12_shared(m,o)){
            if(k==9 && !r->maps) return ARG;
            r->maps+=k==8?1:-1;
            if(k==8 && A(3)) PUT(A(3),8,r->shadow);
            return 0;
        }
        if(k==8){
            if(!r->shadow) r->shadow=w_alloc(m,r->desc.Width);
            if(!r->shadow) return OOM;
            if(!upload || !r->maps){
                HRESULT hr=transfer(m,o,range,0);
                if(FAILED(hr)) return HR(hr);
            }
            if(upload && !r->maps && !d12_mirror(m,o,R(r->shadow,r->desc.Width))) return OOM;
            r->maps++;
            if(A(3)) PUT(A(3),8,r->shadow);
            return 0;
        }
        if(!r->maps) return ARG;
        r->maps--;
        u32 hr=upload?HR(transfer(m,o,range,1)):0;
        if(!r->maps){free(renderer(m)->uploaded[o->slot]);renderer(m)->uploaded[o->slot]=NULL;}
        return hr;
    }
    case 10:if(a) *OUT12(D3D12_RESOURCE_DESC,a)=r->desc;return a;
    case 11:return d12_handle(o,1);
    case 14:
        if(a) *OUT12(D3D12_HEAP_PROPERTIES,a)=r->mem;
        if(b) PUT(b,4,r->flags);
        return 0;
    default:return UNSUPPORTED;
    }
}

typedef struct Pending {u64 next,value,event;} Pending;
void d12_free_events(Machine *m,Object *o)
{
    while(o->data){
        u64 p=o->data;o->data=GET(p,8);w_free(m,p);
    }
}
static u64 complete(Machine *m,Object *o)
{
    ID3D12Fence *f=HOST(o->va,FENCE);
    u64 value=ID3D12Fence_GetCompletedValue(f);
    if(value==UINT64_MAX) return value;
    if(value!=o->value && !d12_flush(m,0)) m->cpu.trap=1;
    o->value=value;
    u64 *link=&o->data;
    while(*link){
        Pending *p=OUT12(Pending,*link);
        if(p->value<=value){
            PUT(p->event,4,1);
            u64 old=*link;*link=p->next;w_free(m,old);
        }else link=&p->next;
    }
    return value;
}
u64 d12_fence(Machine *m,Object *o,UINT k)
{
    ID3D12Fence *f=HOST(o->va,FENCE);
    if(k==8) return complete(m,o);
    u64 a=A(1),b=A(2);
    if(k==9){
        if(b && (b<HEAP64 || b>m->d.brk-8)) return ARG;
        if(!b || (complete(m,o)<a && a<=o->pending)){
            HRESULT hr=ID3D12Fence_SetEventOnCompletion(f,a,NULL);
            if(FAILED(hr)) return HR(hr);
        }
        if(complete(m,o)>=a){if(b) PUT(b,4,1);return 0;}
        u64 addr=w_alloc(m,sizeof(Pending));
        if(!addr) return OOM;
        Pending *p=OUT12(Pending,addr);
        p->next=o->data;p->value=a;p->event=b;o->data=addr;return 0;
    }
    if(k==10){
        HRESULT hr=ID3D12Fence_Signal(f,a);
        if(SUCCEEDED(hr)){o->pending=a;complete(m,o);}
        return HR(hr);
    }
    return UNSUPPORTED;
}
static HRESULT execute(Machine *m,ID3D12CommandQueue *q,D3D12_COMMAND_LIST_TYPE type,UINT n,u64 a)
{
    if(!n || !a || n>LIMIT || !d12_flush(m,1)) return E_INVALIDARG;
    ID3D12CommandList **lists=malloc(n*sizeof(*lists));
    if(!lists) return E_OUTOFMEMORY;
    for(UINT i=0;i<n;i++){
        Object *o=d12_find(m,GET(a+8ull*i,8),LIST);
        if(!o || o->list.type!=(UINT)type || !o->list.closed || !d12_submitted(m,o)){free(lists);return E_INVALIDARG;}
        lists[i]=HOST(o->va,LIST);
    }
    ID3D12CommandQueue_ExecuteCommandLists(q,n,lists);
    free(lists);
    return S_OK;
}
u64 d12_queue(Machine *m,Object *o,UINT k)
{
    ID3D12CommandQueue *q=HOST(o->va,QUEUE);
    u64 a=A(1),b=A(2);
    if(k==10){
        HRESULT hr=execute(m,q,o->queue.Type,U(1),b);
        if(FAILED(hr)) m->cpu.trap=1;
        return HR(hr);
    }
    if(k>=11 && k<=13) return 0;
    if(k==14 || k==15){
        Object *f=d12_find(m,a,FENCE);
        if(!f) return ARG;
        ID3D12Fence *p=HOST(a,FENCE);
        if(k==15) return HR(ID3D12CommandQueue_Wait(q,p,b));
        HRESULT hr=ID3D12CommandQueue_Signal(q,p,b);
        if(SUCCEEDED(hr)){
            f->pending=b;
            if(f->data) hr=ID3D12Fence_SetEventOnCompletion(p,b,NULL);
            complete(m,f);
        }
        return HR(hr);
    }
    if(k==16 && a) return HR(ID3D12CommandQueue_GetTimestampFrequency(q,OUT12(UINT64,a)));
    if(k==17 && a && b) return HR(ID3D12CommandQueue_GetClockCalibration(q,OUT12(UINT64,a),OUT12(UINT64,b)));
    if(k==18 && a){*OUT12(D3D12_COMMAND_QUEUE_DESC,a)=o->queue;return a;}
    return UNSUPPORTED;
}
