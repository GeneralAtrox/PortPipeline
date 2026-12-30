/* Guest COM apartments and activation via selected subsystem packs. */
#include "w32_packs.h"

int w_guid(u32 va,const u32 id[4])
{
    return va && !memcmp(w_ptr(va,16,0),id,16);
}

u32 w_query(WObject *o,const u32 *a,int match)
{
    static const u32 unknown[]={0,0,0xc0,0x46000000};
    if (!a[2]) return 0x80004003u;
    if (!match && !w_guid(a[1],unknown)) {
        wr32(a[2],0); return 0x80004002u;
    }
    wr32(a[2],o->va); ++o->refs;
    return 0;
}

u32 w_ole(WApi api,const u32 *a)
{
    if (api==A_SHGetMalloc) {
        if (!a[0]) return 0x80004003u;
        w_create(W_SHELL_ALLOC,a[0]); return 0;
    }
    /* The virtual shell has no interactive folder picker or external PIDLs. */
    if (api==A_SHBrowseForFolderA) return 0;
    if (api==A_SHGetPathFromIDListA) {
        if (a[1]) wr8(a[1],0);
        return 0;
    }
    if (api==A_CoFreeUnusedLibraries) return 0;
    if (api==A_CoTaskMemAlloc) { u32 args[]={0,a[0]}; return w_heap(A_GlobalAlloc,args); }
    if (api==A_CoTaskMemFree) { if (a[0]) w_heap(A_GlobalFree,a); return 0; }
    if (api==A_CoInitialize || api==A_CoInitializeEx) {
        u32 mode=api==A_CoInitialize ? 2 : a[1]&2;
        if (w_thread->ole && mode!=w_thread->apartment) return 0x80010106u;
        w_thread->apartment=mode; return w_thread->ole++ ? 1 : 0;
    }
    if (api==A_CoUninitialize) {
        if (w_thread->ole) --w_thread->ole;
        return 0;
    }
    if (!a[4]) return 0x80004003u;
    wr32(a[4],0);
    if (!a[0] || !a[3]) return 0x80004003u;
    if (!w_thread->ole) return 0x800401f0u;
    if (a[1] || !(a[2]&1)) return 0x80040154u;
    for (u32 i=0;w_packs[i];++i) if (w_packs[i]->activate) {
        u32 hr=w_packs[i]->activate(a[0],a[3],a[4]);
        if (hr!=0x80040154u) return hr;
    }
    if (w_trace) fprintf(stderr,"unhandled COM probe cls=%08x iid=%08x\n",rd32(a[0]),rd32(a[3]));
    /* No DirectMusic provider. Allow callers to use their normal audio fallback. */
    return 0x80040154u;
}
