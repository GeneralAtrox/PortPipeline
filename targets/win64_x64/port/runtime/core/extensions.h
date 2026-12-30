/* Lazy roots inside guest RAM. An absent extension costs no arena space. */
#ifndef W64_EXTENSIONS_H
#define W64_EXTENSIONS_H
#include "w64.h"
enum { X_TOKEN, X_PROVIDER, X_PROCESS, X_TRACE, X_DIALOG, X_DRAW,
       X_WINRT, X_DEBUG, X_INPUT, X_PADS, X_SOCK, X_ADDR, X_FX, X_MARKERS, X_MESSAGES,
#ifdef W64_UCRT
       X_UCRT,
#endif
#ifdef W64_SDK
       X_PROFILING, X_STEAM, X_PLAYFAB, X_PRESENCE, X_MF, X_VIDEO,
#endif
#ifdef W64_OFFLINE_SDK
       X_EOS, X_MODIO, X_STOVE,
#endif
       X_COUNT };
static inline void *extension(Machine *m,u32 index,u64 bytes)
{
    u64 slot=m->d.scratch+W_EXTRAS,table=GET(slot,8);
    if(!table){
        table=w_alloc(m,8*X_COUNT);
        if(!table) return NULL;
        PUT(slot,8,table);
    }
    slot=table+8*index;
    u64 p=GET(slot,8);
    if(!p){
        p=w_alloc(m,bytes);
        if(!p) return NULL;
        PUT(slot,8,p);
    }
    return M(p,bytes);
}
/* Only translated entry points may be called as guest SDK callbacks. */
static inline int guest_function(Machine *m,u64 pc)
{
    pc=pc-m->base+m->p->base;
    return w_lookup_code(m->p,pc,0)!=NULL;
}
static inline u64 failed(Machine *m,u32 error){PUT(m->d.scratch+48,4,error);return 0;}
#endif
