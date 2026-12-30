/* Cooperative execution makes an uninterrupted guest read/modify/write
 * atomic. No host locks or process-dependent encoded pointers escape. */
#include "w32_threads.h"
#include "w32_history.h"

static u32 fls_used[128],cleanup[128],values[17][128];

void w_state_fls(Snapshot *s)
{
    SAVE(fls_used); SAVE(cleanup); SAVE(values);
}

static void release_slot(u32 row,u32 i)
{
    u32 value=values[row][i];
    values[row][i]=0;
    if (value && cleanup[i]) w_callback(cleanup[i],&value,1,0);
}

void w_fls_exit(void)
{
    u32 row=(u32)(w_thread-threads);
    for (u32 i=0;i<128;++i) release_slot(row,i);
}

u32 w_fls(WApi api,const u32 *a)
{
    /* The guest supports one active fiber per thread. */
    u32 row=(u32)(w_thread-threads),i=a[0];
    if (api==A_FlsAlloc) {
        for (i=0;i<128;++i) if (!fls_used[i]) {
            fls_used[i]=1; cleanup[i]=a[0]; return i;
        }
        w_error(8); return UINT32_MAX;
    }
    if (i>=128 || fls_used[i]!=1) return w_error(87);
    if (api==A_FlsGetValue) { w_error(0); return values[row][i]; }
    if (api==A_FlsSetValue) { values[row][i]=a[1]; return 1; }
    fls_used[i]=2;
    for (row=0;row<17;++row) release_slot(row,i);
    cleanup[i]=fls_used[i]=0; return 1;
}

static u32 once(WApi api,const u32 *a)
{
    u32 p=a[0],flags=a[1],context=a[2];
    if (api==A_InitOnceComplete) {
        if ((flags&~6u) || (context&3) || ((flags&4) && (context || (flags&2)))) return w_error(87);
        if (rd32(p)!=((flags&2) ? 3u : 1u)) return w_error(87);
        wr32(p,(flags&4) ? 0 : context|2); return 1;
    }
    int execute=api==A_InitOnceExecuteOnce;
    if (execute) flags=0;
    if (flags>2 || (!execute && !context)) return w_error(87);
    for (;;) {
        u32 state=rd32(p);
        if ((state&3)==2) {
            if (!execute) wr32(context,0);
            if (a[3]) wr32(a[3],state&~3u);
            return 1;
        }
        if (flags==1) return w_error(31);
        if (!state || (state==3 && flags==2)) break;
        if (state!=1 || flags==2) return w_error(87);
        w_yield();
    }
    wr32(p,flags==2 ? 3 : 1);
    if (!execute) { wr32(context,1); return 1; }
    u32 args[]={p,context,a[3]};
    if (a[3]) wr32(a[3],0);
    if (!w_callback(a[1],args,3,0)) { wr32(p,0); return 0; }
    u32 result=a[3] ? rd32(a[3]) : 0;
    if (result&3) { wr32(p,0); return w_error(87); }
    wr32(p,result|2); return 1;
}

static u32 open_sync(WApi api,u32 name)
{
    int wide=api==A_OpenEventW || api==A_OpenSemaphoreW;
    u32 type=api==A_OpenEventW || api==A_OpenEventA ? W_EVENT : W_SEMAPHORE;
    if (wide && name) name=w_narrow(name);
    if (!name || !rd8(name)) return w_error(87);
    for (u32 i=1;i<512;++i) if (handles[i].type && !strcmp(w_str(name),handles[i].name)) {
        if (handles[i].type!=type) return w_error(6);
        ++handles[i].refs; return 256+i;
    }
    return w_error(2);
}

static u32 srw(WApi api,u32 p)
{
    int exclusive=api==A_AcquireSRWLockExclusive || api==A_TryAcquireSRWLockExclusive;
    int attempt=api==A_TryAcquireSRWLockShared || api==A_TryAcquireSRWLockExclusive;
    while (exclusive ? rd32(p)!=0 : rd32(p)==UINT32_MAX) {
        if (attempt) return 0;
        w_yield();
    }
    wr32(p,exclusive ? UINT32_MAX : rd32(p)+1); return 1;
}

u32 w_concurrency(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_EncodePointer: case A_DecodePointer: return p^0x56ca19edu;
    case A_EncodeSystemPointer: case A_DecodeSystemPointer: return p^0x9d42a3b7u;
    case A_InitializeSListHead: wr32(p,0); wr32(p+4,0); return 0;
    case A_QueryDepthSList: return rd16(p+4);
    case A_InterlockedPushEntrySList: {
        u32 head=rd32(p);
        wr32(q,head); wr32(p,q); wr16(p+4,rd16(p+4)+1); wr16(p+6,rd16(p+6)+1);
        return head;
    }
    case A_InterlockedPopEntrySList: case A_InterlockedFlushSList: {
        u32 head=rd32(p);
        if (!head) return 0;
        int pop=api==A_InterlockedPopEntrySList;
        wr32(p,pop ? rd32(head) : 0); wr16(p+4,pop ? rd16(p+4)-1u : 0); return head;
    }
    case A_InterlockedExchangeAdd: { u32 old=rd32(p); wr32(p,old+q); return old; }
    case A_SetCriticalSectionSpinCount: { u32 old=rd32(p+20); wr32(p+20,q); return old; }
    case A_InitializeCriticalSectionEx:
        if (r&~0x01000000u) return w_error(87);
        w_extended(A_InitializeCriticalSectionAndSpinCount,a); wr32(p+20,q); return 1;
    case A_InitOnceInitialize: case A_InitializeSRWLock: wr32(p,0); return 0;
    case A_InitOnceExecuteOnce: case A_InitOnceBeginInitialize: case A_InitOnceComplete: return once(api,a);
    case A_TryAcquireSRWLockShared: case A_TryAcquireSRWLockExclusive:
    case A_AcquireSRWLockShared: case A_AcquireSRWLockExclusive: return srw(api,p);
    case A_ReleaseSRWLockShared: wr32(p,rd32(p)-1); return 0;
    case A_ReleaseSRWLockExclusive: wr32(p,0); return 0;
    case A_OpenEventA: case A_OpenEventW: case A_OpenSemaphoreA: case A_OpenSemaphoreW: return open_sync(api,r);
    case A_CreateEventExA: case A_CreateEventExW: {
        u32 v[]={p,r&1,(r>>1)&1,q};
        return r>3 ? w_error(87) : w_sync(api==A_CreateEventExA ? A_CreateEventA : A_CreateEventW,v);
    }
    case A_CreateMutexExA: case A_CreateMutexExW: {
        u32 v[]={p,r,q};
        return r>1 ? w_error(87) : w_sync(api==A_CreateMutexExA ? A_CreateMutexA : A_CreateMutexW,v);
    }
    case A_CreateSemaphoreExA: case A_CreateSemaphoreExW:
        return a[4] ? w_error(87) : w_sync(api==A_CreateSemaphoreExA ? A_CreateSemaphoreA : A_CreateSemaphoreW,a);
    case A_WaitForMultipleObjectsEx:
        if (a[4] && w_read_ex(A_SleepEx,(u32[]){0,1,0})==192) return 192;
        return w_extended(A_WaitForMultipleObjects,a);
    case A_SignalObjectAndWait: {
        WHandle *h=w_handle(p,0);
        u32 v[]={p,1,0};
        if (!h || (h->type!=W_EVENT && h->type!=W_MUTEX && h->type!=W_SEMAPHORE)) {
            w_error(6); return UINT32_MAX;
        }
        if (!w_sync(h->type==W_EVENT ? A_SetEvent : h->type==W_MUTEX ? A_ReleaseMutex : A_ReleaseSemaphore,v))
            return UINT32_MAX;
        return w_read_ex(A_WaitForSingleObjectEx,a+1);
    }
    case A_GetThreadId: case A_SetThreadAffinityMask: {
        WHandle *h=w_handle(p,W_THREAD);
        WThread *t=p==0xfffffffe ? w_thread : h ? h->data : NULL;
        if (!t) return w_error(6);
        if (api==A_GetThreadId) return t->tid;
        return q==1 ? 1 : w_error(87);
    }
    case A_GetProcessId: case A_SetProcessAffinityMask: case A_IsWow64Process:
        if (p!=UINT32_MAX) return w_error(6);
        if (api==A_IsWow64Process) { if (!q) return w_error(87); wr32(q,0); }
        return api==A_SetProcessAffinityMask && q!=1 ? w_error(87) : 1;
    case A_GetCurrentProcessorNumber: return 0;
    case A_GetTickCount64: w_thread->cpu.edx=0; return w_ms;
    default: return w_error(87);
    }
}
