/* The object directory, descriptors, host pointers and resource state
   are immutable during a grant. A list owns its command log, bindings,
   draw count and native command stream. Barriers update resource state
   only at submission. Only guest addresses appear in F6. */
#include "bridge.h"

/* Save each list's original references once, including multiple resets
   during one grant. A null parent is valid for CreateCommandList1. */
void d12_replace(Machine *m,Object *o,u64 allocator,u64 pso)
{
    if(o->parent==allocator && o->list.initial==pso) return;
    if(!m->pending_fault){
        hold(m,allocator);hold(m,pso);
        d12_drop(m,o->parent);d12_drop(m,o->list.initial);
        return;
    }
    Recording *r=renderer(m)->recording+o->slot;
    if(r->next) return;
    r->allocator=o->parent;r->pso=o->list.initial;
    /* Slot+1 is a link, UINT_MAX terminates a nonempty chain. Only the
       owner traverses it, after WaitAll has published every next field. */
    long prior=_InterlockedExchange(&m->live->resets,(long)o->slot+1);
    r->next=prior?(UINT)prior:UINT_MAX;
}

void d12_publish(Machine *m)
{
    UINT first=(UINT)m->live->resets;
    Recording *slots=renderer(m)->recording;
    /* Cross-list exchanges can move the last reference between lists.
       Retain all final pairs before releasing any of the previous pairs. */
    for(UINT link=first;link!=UINT_MAX;link=slots[link-1].next){
        Object *o=at(m,link-1);
        hold(m,o->parent);hold(m,o->list.initial);
    }
    while(first!=UINT_MAX){
        Recording *r=slots+first-1;
        d12_drop(m,r->allocator);d12_drop(m,r->pso);
        first=r->next;r->next=0;
    }
    m->live->resets=0;
}

int d12_parallel(Machine *m)
{
    UINT k=(UINT)((m->cpu.rip-DX12PROC)/8);
    if(k<8 || k>59 || !m->gpu || m->gpu_io!=d12_store) return 0;
    Object *o=d12_find(m,A(0),0);
    if(!o || (o->kind!=LIST && !(o->kind==ALLOC && k==8))) return 0;
    Recording *slots=renderer(m)->recording,*r=slots+o->slot;
    if(_InterlockedCompareExchange(&r->busy,1,0)) return 0;
    Recording *allocator=NULL;
    if(k==10){
        Object *a=d12_find(m,A(1),ALLOC);
        if(a){
            allocator=slots+a->slot;
            if(_InterlockedCompareExchange(&allocator->busy,1,0)){
                _InterlockedExchange(&r->busy,0);return 0;
            }
        }
    }
    u32 result=o->kind==ALLOC?
        HR(ID3D12CommandAllocator_Reset((ID3D12CommandAllocator *)HOST(o->va,ALLOC))):
        d12_list(m,o,k);
    if(allocator) _InterlockedExchange(&allocator->busy,0);
    _InterlockedExchange(&r->busy,0);
    /* Only append signals a retry. Never reissue a native Close/Reset,
       even when the driver itself returns E_OUTOFMEMORY. */
    if(k>=11 && result==OOM) return 0;
    m->cpu.rax=result;
    return 1;
}
