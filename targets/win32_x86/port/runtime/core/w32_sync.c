#include <windows.h>
#include "w32.h"
#include "w32_threads.h"

static u32 wait_one(WHandle *h,u32 timeout)
{
    if (h->type!=W_MUTEX && h->type!=W_EVENT && h->type!=W_THREAD && h->type!=W_SEMAPHORE) {
        w_error(6); return UINT32_MAX;
    }
    u32 begin=w_ms;
    for (;;) {
        if (h->type==W_SEMAPHORE && h->count) { --h->count; return 0; }
        if (h->type==W_EVENT && h->count) {
            if (!h->manual) h->count=0;
            return 0;
        }
        if (h->type==W_MUTEX && (!h->owner || h->owner==w_thread->tid)) {
            u32 abandoned=h->manual; h->manual=0;
            h->owner=w_thread->tid; ++h->count;
            return abandoned ? 128 : 0;
        }
        if (h->type==W_THREAD && ((WThread *)h->data)->done) return 0;
        if (timeout!=UINT32_MAX && w_ms-begin>=timeout) return 258;
        w_wait();
    }
}

u32 w_sync(WApi api,const u32 *a)
{
    if (api==A_ExitThread) { w_thread->exit_code=a[0]; w_retire(); }
    if (api==A_CreateThread) return w_start(a);
    u32 cell=w_thread->teb+16;
    if (api==A_ConvertThreadToFiber) {
        if (rd32(cell)) return w_error(1280);
        u32 alloc[]={64,32},p=w_heap(A_GlobalAlloc,alloc);
        if (!p) return w_error(8);
        wr32(p,a[0]); wr32(cell,p); return p;
    }
    if (api==A_ConvertFiberToThread) {
        u32 p=rd32(cell);
        if (!p) return w_error(1281);
        wr32(cell,0); w_heap(A_GlobalFree,&p); return 1;
    }
    int wide=api==A_CreateEventW || api==A_CreateMutexW || api==A_CreateSemaphoreW || api==A_OpenMutexW;
    if (wide || api==A_OpenMutexA || api==A_CreateMutexA || api==A_CreateEventA || api==A_CreateSemaphoreA) {
        u32 type=api==A_CreateEventA || api==A_CreateEventW ? W_EVENT :
            api==A_CreateSemaphoreA || api==A_CreateSemaphoreW ? W_SEMAPHORE : W_MUTEX;
        if (type==W_SEMAPHORE && ((s32)a[2]<=0 || a[1]>a[2])) return w_error(87);
        u32 name=a[type==W_MUTEX ? 2 : 3];
        if (wide && name) { name=w_narrow(name); if (!name) return w_error(123); }
        const char *s=name ? w_str(name) : "";
        if (strlen(s)>=260) return w_error(123);
        for (u32 i=1;*s && i<512;++i) if (handles[i].type && !strcmp(s,handles[i].name)) {
            if (handles[i].type!=type) return w_error(6);
            ++handles[i].refs;
            w_error(183); return i+256;
        }
        if (api==A_OpenMutexW || api==A_OpenMutexA) return w_error(2);
        u32 id=w_new(type,NULL);
        WHandle *h=w_handle(id,type);
        strcpy_s(h->name,sizeof h->name,s);
        if (type==W_EVENT) { h->manual=a[1]; h->count=a[2]; }
        else if (type==W_SEMAPHORE) { h->manual=a[2]; h->count=a[1]; }
        else if (a[1]) { h->owner=w_thread->tid; h->count=1; }
        w_error(0); return id;
    }
    WHandle *h=w_handle(a[0],0);
    if (!h) {
        w_error(6); return api==A_WaitForSingleObject ? UINT32_MAX : 0;
    }
    if (api==A_CloseHandle) { w_close(a[0]); return 1; }
    if (api==A_WaitForSingleObject) return wait_one(h,a[1]);
    if (api==A_ReleaseSemaphore && h->type==W_SEMAPHORE) {
        if ((s32)a[1]<=0) return w_error(87);
        if (a[1]>h->manual-h->count) return w_error(298);
        if (a[2]) wr32(a[2],h->count);
        h->count+=a[1]; return 1;
    }
    if (api==A_PulseEvent && h->type==W_EVENT) {
        h->count=1; w_advance(1); h->count=0; return 1;
    }
    if (api==A_ResetEvent && h->type==W_EVENT) { h->count=0; return 1; }
    if (api==A_SetEvent && h->type==W_EVENT) { h->count=1; return 1; }
    if (api==A_ReleaseMutex && h->type==W_MUTEX && h->owner==w_thread->tid) {
        if (!--h->count) h->owner=0;
        return 1;
    }
    return w_error(288);
}
