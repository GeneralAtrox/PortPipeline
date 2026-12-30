/* Host-only, per-machine call sites. Only sealed, generated internal
   entries have a fast path. Rebase, F6, remapping and observers miss. */
#pragma once
enum { W64_SITES=4096 };
typedef struct W64FastIC {
    u64 site,target,generation;
    X64Fn *part;
} W64FastIC;

static inline int w64_continue(X64Cpu *cpu)
{
    /* Only translated parts spend the grant. The dispatcher checked the
       map, observers and code seal. No import runs until the grant ends. */
    return x64_take_leaf(cpu);
}
static inline int w64_enter(X64Cpu *cpu,X64Fn *part)
{
    Machine *m=cpu->context;
    if(!part || m->depth>=8 || !w64_continue(cpu)) return 0;
    ++m->depth;
    return 1;
}
static inline void w64_leave(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    --m->depth;
}
#ifndef __clang__
/* MSVC has no musttail. Limit the host stack to one extra dispatch
   outside bounded direct calls. Never recurse through an unbounded loop. */
static inline void w64_next(X64Cpu *cpu,X64Fn *part)
{
    Machine *m=cpu->context;
    if(!m->depth && w64_enter(cpu,part)){
        part(cpu);
        w64_leave(cpu);
    }
}
#endif
X64Fn *w64_resolve(Machine *m,W64FastIC *slot,u64 site,u64 target);
static __forceinline W64FastIC *w64_site(Machine *m,u64 site)
{
    return m->sites+(((u32)site*2654435761u)>>20);
}
static __forceinline X64Fn *w64_ic(X64Cpu *cpu,u64 site,u64 target)
{
    Machine *m=cpu->context;
    if(!m->left || !m->sites || m->depth || cpu->trap) return NULL;
    W64FastIC *slot=w64_site(m,site);
    if(slot->site==site && slot->target==target && slot->generation==m->generation)
        return slot->part;
    return w64_resolve(m,slot,site,target);
}

/* The same sorted lookup serves normal dispatch, guarded calls and probes.
   Small programs and standalone runtime fixtures retain flat arrays. */
static inline const WEntry *w_lookup_code(const WProgram *p,u64 pc,int require_leaf)
{
    u32 lo=0,hi=p->ncode;
    const WEntry *code=p->code;
    const u8 *eligible=p->eligible;
    if(!hi) return NULL;
    if(p->pages){
        u32 first=0,end=(hi-1)/W_ENTRY_COUNT+1;
        while(first+1<end){
            u32 j=first+(end-first)/2;
            if(p->pages[j].code[0].pc<=pc) first=j;else end=j;
        }
        code=p->pages[first].code;
        eligible=p->pages[first].eligible;
        hi-=first*W_ENTRY_COUNT;
        if(hi>W_ENTRY_COUNT) hi=W_ENTRY_COUNT;
    }
    u32 count=hi;
    while(lo<hi){
        u32 j=lo+(hi-lo)/2;
        if(code[j].pc<pc) lo=j+1;else hi=j;
    }
    if(lo==count || code[lo].pc!=pc || (require_leaf && (!eligible || !eligible[lo]))) return NULL;
    return code+lo;
}
