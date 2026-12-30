#include <windows.h>
#include "w32.h"

WHandle handles[512];
u32 w_new(u32 type,void *data)
{
    for (u32 i=1;i<512;++i) if (!handles[i].type) {
        handles[i].type=type; handles[i].refs=1; handles[i].data=data;
        return i+256;
    }
    w_fail("handle limit",type);
}

WHandle *w_handle(u32 id,u32 type)
{
    if (id<257 || id>=768) return NULL;
    WHandle *h=handles+id-256;
    return h->type && (!type || h->type==type) ? h : NULL;
}

void w_close(u32 id)
{
    WHandle *h=w_handle(id,0);
    if (!h || --h->refs) return;
    if (h->type==W_FILE && h->data) CloseHandle(h->data);
    if (h->type==W_PIPE) {
        u32 live=rd32(h->owner+12)&~(1u<<h->access);
        if (live) wr32(h->owner+12,live);
        else w_heap(A_GlobalFree,&h->owner);
    }
    if (h->type==W_DIGEST && h->owner) w_heap(A_GlobalFree,&h->owner);
    if (h->type==W_MAPPING) {
        if (h->owner) w_close(h->owner);
        if (h->manual) {
            u32 release[]={h->manual,0,MEM_RELEASE};
            w_virtual(A_VirtualFree,release);
        }
    }
    if (h->type==W_FIND && h->data) w_find_close(h->data);
    memset(h,0,sizeof *h);
}

/* Anonymous pipes are bounded guest queues. No host IPC endpoints. */
u32 w_pipe(WApi api,const u32 *a)
{
    if (api==A_CreatePipe) {
        u32 size=a[3] ? a[3] : 4096;
        if (size>0x100000 || !a[0] || !a[1]) return w_error(87);
        u32 args[]={64,size+16},p=w_heap(A_GlobalAlloc,args);
        if (!p) return 0;
        u32 r=w_new(W_PIPE,NULL),w=w_new(W_PIPE,NULL);
        w_handle(r,W_PIPE)->owner=p; w_handle(w,W_PIPE)->owner=p;
        w_handle(w,W_PIPE)->access=1;
        wr32(p,size); wr32(p+12,3);
        wr32(a[0],r); wr32(a[1],w); return 1;
    }
    WHandle *h=w_handle(a[0],W_PIPE);
    int write=api==A_WriteFile,peek=api==A_PeekNamedPipe;
    if (!h || h->access!=(u32)write) return w_error(6);
    u32 p=h->owner,size=rd32(p),head=rd32(p+4),n=rd32(p+8),live=rd32(p+12);
    if (a[3]) wr32(a[3],0);
    if ((write && !(live&1)) || (!write && !n && !(live&2))) return w_error(109);
    if (!peek && a[4]) return w_error(87);
    if (peek) {
        if (a[4]) wr32(a[4],n);
        if (a[5]) wr32(a[5],0);
    }
    u32 count=write ? size-n : n;
    if (count>a[2]) count=a[2];
    if (count && !a[1]) return w_error(87);
    if (!count && !peek && a[2]) return w_error(232);
    for (u32 j=0;j<count;++j) {
        if (write) wr8(p+16+(head+n+j)%size,rd8(a[1]+j));
        else wr8(a[1]+j,rd8(p+16+(head+j)%size));
    }
    if (!peek) {
        if (!write) wr32(p+4,(head+count)%size);
        wr32(p+8,write ? n+count : n-count);
    }
    if (a[3]) wr32(a[3],count);
    return 1;
}
