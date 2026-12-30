/* Only the simulated process is visible to guest debugging libraries.
 * No host PIDs, privileged operations, service manager or external pipes. */
#include <windows.h>
#include <bcrypt.h>
#include "w32_loader.h"
#include "w32_threads.h"

static u32 thread_info(WApi api,const u32 *a)
{
    WHandle *h=w_handle(a[0],W_THREAD);
    WThread *t=h ? h->data : a[0]==0xfffffffe ? w_thread : NULL;
    if (!t || t->done) { w_error(6); return api==A_SetThreadIdealProcessor ? UINT32_MAX : 0; }
    u32 p=a[1];
    if (api==A_SetThreadIdealProcessor) {
        if (p && p!=32) { w_error(87); return UINT32_MAX; }
        return 0;
    }
    if (api==A_GetThreadTimes) {
        u64 elapsed=(u64)w_ms*10000;
        for (u32 i=1;i<=4;++i) memset(w_ptr(a[i],8,1),0,8);
        memcpy(w_ptr(a[4],8,1),&elapsed,8); return 1;
    }
    if (api==A_GetThreadSelectorEntry) {
        if (p!=t->cpu.seg[4]) return w_error(87);
        wr32(a[2],(t->teb<<16)|4095);
        wr32(a[2]+4,(t->teb&0xff000000u)|0x40f200|((t->teb>>16)&255));
        return 1;
    }
    if (!p || !t->suspended || t==w_thread) return w_error(87);
    if (rd32(p)&~0x10007u) return w_error(50);
    w_context(&t->cpu,p,t->site);
    return 1;
}

static u32 process_info(WApi api,const u32 *a)
{
    if (a[0]!=UINT32_MAX) return w_error(6);
    u32 p=a[1],q=a[2];
    switch (api) {
    case A_GetProcessAffinityMask:
        if (!p || !q) return w_error(87);
        wr32(p,1); wr32(q,1); return 1;
    case A_GetProcessWorkingSetSize:
        if (!p || !q) return w_error(87);
        wr32(p,1<<20); wr32(q,256<<20); return 1;
    case A_SetProcessWorkingSetSize: return w_error(5);
    case A_ReadProcessMemory: {
        u32 n=a[3];
        if (a[4]) wr32(a[4],0);
        if (!n) return 1;
        if (!w_span(p,n,0) || !w_span(q,n,1)) return w_error(299);
        memmove(w_ptr(q,n,1),w_ptr(p,n,0),n);
        if (a[4]) wr32(a[4],n);
        return 1;
    }
    case A_VirtualQueryEx: return w_virtual(A_VirtualQuery,a+1);
    case A_GetProcessMemoryInfo: {
        if (!p || q<40) return w_error(122);
        u32 bytes=0;
        for (u32 i=0;i<sizeof w_prot;++i) if (w_prot[i]) bytes+=4096;
        u32 stats[]={40,0,bytes,bytes,0,0,0,0,bytes,bytes};
        memcpy(w_ptr(p,40,1),stats,40); return 1;
    }
    default: return 1; /* FlushInstructionCache: writes already invalidate translations. */
    }
}

static u32 path_info(WApi api,const u32 *a)
{
    if (api==A_CopyFileW) {
        u32 copy[]={w_narrow(a[0]),w_narrow(a[1]),a[2]};
        return copy[0] && copy[1] ? w_extended(A_CopyFileA,copy) : w_error(123);
    }
    if (api==A_SHCreateDirectoryExA) {
        if (!a[1]) return 87;
        return w_journal(A_CreateDirectoryA,a+1,w_file) ? 0 : rd32(w_thread->teb+52);
    }
    if (api==A_GetSystemDirectoryW) {
        static const char path[]=GUEST_ROOT "Windows\\System32";
        if (a[1]<sizeof path) return sizeof path;
        for (u32 i=0;i<sizeof path;++i) wr16(a[0]+2*i,(u8)path[i]);
        return sizeof path-1;
    }
    if (api==A_PathGetCharTypeW) {
        u32 ch=a[0]&65535;
        if (ch<32 || (ch<128 && strchr("\"<>|",(int)ch))) return 0;
        if (ch==42 || ch==63) return 4;
        if (ch==47 || ch==58 || ch==92) return 8;
        return ch>127 || strchr(" +,;=[]",(int)ch) ? 1 : 3;
    }
    if (!a[0]) return 0;
    u32 file=a[0],dot=0,end=file;
    while (rd8(end)) {
        u32 ch=rd8(end++);
        if (ch==47 || ch==92 || ch==58) { file=end; dot=0; }
        if (ch==46) dot=end-1;
    }
    return api==A_PathFindFileNameA ? file : dot ? dot : end;
}

/* Replay the very same bytes on a historical seek. The provider handle
 * and buffer length are checked before consuming the journal entry. */
static u32 random_bytes(WApi api,const u32 *a)
{
    if (BCryptGenRandom(NULL,w_ptr(a[1],a[2],1),a[2],BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return api==A_UuidCreate ? 14 : w_error(31);
    if (api==A_CryptGenRandom) return 1;
    u32 p=a[1];
    wr8(p+7,(rd8(p+7)&15)|64); wr8(p+8,(rd8(p+8)&63)|128);
    return 0;
}

u32 w_diagnostics(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_PathFindExtensionA: case A_PathFindFileNameA: case A_PathGetCharTypeW:
    case A_CopyFileW: case A_SHCreateDirectoryExA: case A_GetSystemDirectoryW: return path_info(api,a);
    case A_GetThreadSelectorEntry: case A_GetThreadTimes: case A_GetThreadContext:
    case A_SetThreadIdealProcessor: return thread_info(api,a);
    case A_GetProcessMemoryInfo: case A_GetProcessAffinityMask: case A_GetProcessWorkingSetSize:
    case A_SetProcessWorkingSetSize: case A_ReadProcessMemory: case A_VirtualQueryEx:
    case A_FlushInstructionCache: return process_info(api,a);
    case A_IsDebuggerPresent: return 0;
    case A_GetPerformanceInfo: {
        if (!p || q<56) return w_error(122);
        u32 info[]={56,98304,393216,98304,262144,196608,0,0,0,0,4096,0,1,0};
        for (u32 i=0;i<512;++i) if (handles[i].type) ++info[11];
        for (u32 i=0;i<17;++i) if (threads[i].teb && !threads[i].done) ++info[13];
        memcpy(w_ptr(p,56,1),info,56); return 1;
    }
    case A_GetSystemPowerStatus:
        wr32(p,0x00ff8001); wr32(p+4,UINT32_MAX); wr32(p+8,UINT32_MAX); return 1;
    case A_VirtualLock: case A_VirtualUnlock: return w_span(p,q,0) ? 1 : w_error(487);
    case A_ZwLockVirtualMemory: case A_ZwUnlockVirtualMemory:
        return p==UINT32_MAX && w_span(q,4,0) && w_span(r,4,0) && rd32(r) &&
               w_span(rd32(q),rd32(r),0) ? 0 : 0xc000000du;
    case A_HeapSetInformation: return w_error(50);
    case A_LookupPrivilegeValueA: {
        static const struct { const char *name; u32 luid; } privileges[]={
            {"SeBackupPrivilege",17},{"SeRestorePrivilege",18},{"SeShutdownPrivilege",19},
            {"SeDebugPrivilege",20},{"SeChangeNotifyPrivilege",23},{"SeIncreaseBasePriorityPrivilege",14}
        };
        if (p || !q || !r) return w_error(1313);
        for (u32 i=0;i<sizeof privileges/sizeof *privileges;++i)
            if (!_stricmp(w_str(q),privileges[i].name)) {
                wr32(r,privileges[i].luid); wr32(r+4,0); return 1;
            }
        return w_error(1313);
    }
    case A_OpenSCManagerA: case A_OpenSCManagerW:
    case A_OpenServiceA: case A_OpenServiceW: return w_error(5);
    case A_CreateNamedPipeA: case A_CreateNamedPipeW: w_error(5); return UINT32_MAX;
    case A_ConnectNamedPipe: case A_DisconnectNamedPipe: case A_SetNamedPipeHandleState: return w_error(6);
    case A_CryptGenRandom: {
        if (!w_handle(p,W_PROVIDER)) return w_error(6);
        u32 args[]={p,r,q};
        return q ? w_journal(api,args,random_bytes) : 1;
    }
    case A_UuidCreate: {
        u32 args[]={0,p,16};
        return p ? w_journal(api,args,random_bytes) : 87;
    }
    case A_ConvertDefaultLocale: return p==0x400 || p==0x800 ? 1033 : p;
    case A_CreateStdAccessibleObject: if (a[3]) wr32(a[3],0); return 0x80004001u;
    case A_LresultFromObject: return 0x80004001u;
    default: return w_error(5);
    }
}
