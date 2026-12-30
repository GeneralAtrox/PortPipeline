/* Guest OS services and explicit offline/unavailable device failures. */
#include "w32_files.h"
#include <objbase.h>
#include "w32_loader.h"
#include "w32_threads.h"
#include "w32_history.h"

WHandler w_registry,w_copy_file,w_gdi;

static u32 length16(u32 p)
{
    u32 n=0;
    while (rd16(p+2*n)) ++n;
    return n;
}

static u32 wide(const char *s,u32 out,u32 count)
{
    u32 n=(u32)strlen(s);
    if (count<=n) return n+1;
    for (u32 i=0;i<=n;++i) wr16(out+i*2,(u8)s[i]);
    return n;
}

static u32 path_string(const char *value,u32 out,u32 size)
{
    u32 n=(u32)strlen(value);
    if (size<=n) return n+1;
    memcpy(w_ptr(out,n+1,1),value,n+1);
    return n;
}

static u32 ansi(u32 p)
{
    char path[260];
    for (u32 i=0;i<260;++i) {
        u32 c=rd16(p+i*2);
        if (c>255) return 0;
        path[i]=(char)c;
        if (!c) return w_string(path);
    }
    return 0;
}

static u32 read_attributes(WApi api,const u32 *a)
{
    (void)api;
    u32 p=a[0],out=a[1];
    WPath path;
    WIN32_FILE_ATTRIBUTE_DATA f;
    if (w_path(&path,w_str(p),0) &&
        ((!path.disc && GetFileAttributesExA(path.save,GetFileExInfoStandard,&f)) ||
        ((path.disc || !w_hidden(path.media)) && GetFileAttributesExA(path.media,GetFileExInfoStandard,&f)))) {
        if (path.disc) f.dwFileAttributes|=FILE_ATTRIBUTE_READONLY;
        if (!out) return f.dwFileAttributes;
        memcpy(w_ptr(out,sizeof f,1),&f,sizeof f); return 1;
    }
    w_error(2); return out ? 0 : UINT32_MAX;
}

/* Guest code commonly probes a save before creating it. Boot replay
 * must observe that original miss even after a later successful write. */
static u32 attributes(u32 p,u32 out)
{
    u32 args[]={p,out};
    return w_journal(out ? A_GetFileAttributesExA : A_GetFileAttributesA,args,read_attributes);
}

static u32 critical(WApi api,u32 p)
{
    if (api==A_InitializeCriticalSection || api==A_InitializeCriticalSectionAndSpinCount) {
        memset(w_ptr(p,24,1),0,24); wr32(p+4,UINT32_MAX); return 1;
    }
    if (api==A_DeleteCriticalSection) return 0;
    u32 tid=w_thread->tid;
    if (api==A_LeaveCriticalSection) {
        if (rd32(p+12)!=tid) return w_error(288);
        if (rd32(p+8)==1) wr32(p+12,0);
        wr32(p+8,rd32(p+8)-1); wr32(p+4,rd32(p+4)-1); return 0;
    }
    while (rd32(p+12) && rd32(p+12)!=tid) {
        if (api==A_TryEnterCriticalSection) return 0;
        w_yield();
    }
    wr32(p+12,tid); wr32(p+8,rd32(p+8)+1); wr32(p+4,rd32(p+4)+1);
    return 1;
}

static u32 wait_many(const u32 *a)
{
    if (!a[0] || a[0]>64) { w_error(87); return UINT32_MAX; }
    u32 begin=w_ms;
    for (;;) {
        u32 ready=0;
        for (u32 i=0;i<a[0];++i) {
            WHandle *h=w_handle(rd32(a[1]+4*i),0);
            if (!h) { w_error(6); return UINT32_MAX; }
            if ((h->type==W_MUTEX && (!h->owner || h->owner==w_thread->tid)) ||
                (h->type==W_THREAD && ((WThread *)h->data)->done) || ((h->type==W_EVENT || h->type==W_SEMAPHORE) && h->count)) {
                if (!a[2]) {
                    u32 args[]={rd32(a[1]+4*i),0};
                    return w_sync(A_WaitForSingleObject,args)+i;
                }
                ++ready;
            }
        }
        if (ready==a[0]) {
            for (u32 i=0;i<a[0];++i) {
                u32 args[]={rd32(a[1]+4*i),0};
                w_sync(A_WaitForSingleObject,args);
            }
            return 0;
        }
        if (w_ms-begin>=a[3]) return 258;
        w_wait();
    }
}

u32 w_extended(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_Beep: if (p<37 || p>32767) return w_error(87); w_advance(q); return 1;
    case A_PrintDlgA: return w_error(1223);
    case A_EnumPrintersW:
        if (a[5]) wr32(a[5],0);
        if (a[6]) wr32(a[6],0);
        return 1;
    case A_GetDefaultPrinterW: if (q) wr32(q,0); return w_error(2);
    case A_OpenPrinterW: if (q) wr32(q,0); return w_error(1801);
    case A_GetPrinterW: case A_ClosePrinter: return w_error(6);
    case A_StartDocA: case A_StartPage: case A_EndPage: case A_EndDoc: w_error(6); return UINT32_MAX;
    case A_LoadBitmapA: {
        if (!w_has_gdi) return w_error(120);
        u32 args[]={p,q,2};
        args[1]=w_resource(A_FindResourceA,args);
        if (!args[1]) return 0;
        u32 src=w_resource(A_LoadResource,args),size=w_resource(A_SizeofResource,args);
        if (size<40 || rd32(src)!=40 || rd32(src+16) || rd16(src+12)!=1) return w_error(13);
        u32 width=rd32(src+4),height=rd32(src+8),bits=rd16(src+14);
        if (height>>31) height=0-height;
        if (!width || width>4096 || !height || height>4096 || (bits!=8 && bits!=24 && bits!=32)) return w_error(13);
        u32 pitch=(width*(bits/8)+3)&~3u;
        u32 colors=bits==8 ? (rd32(src+32) ? rd32(src+32) : 256) : 0;
        if (colors>256 || 40+4*colors+pitch*height>size) return w_error(13);
        u32 info=w_thread->cpu.esp-48;
        memcpy(w_ptr(info,40,1),w_ptr(src,40,0),40); wr16(info+14,32);
        u32 dib[]={0,info,0,info+40,0,0};
        u32 result=w_gdi(A_CreateDIBSection,dib);
        if (!result) return 0;
        u32 pixels=rd32(info+40);
        for (u32 y=0;y<height;++y) for (u32 x=0;x<width;++x) {
            u32 addr=src+40+4*colors+y*pitch+x*(bits/8);
            if (bits==8) addr=src+40+4*(rd8(addr)%colors);
            wr32(pixels+4*(y*width+x),rd8(addr)|(rd8(addr+1)<<8)|(rd8(addr+2)<<16));
        }
        return result;
    }
    case A_SetLastError: return w_error(p);
    case A_LocalAlloc: return w_heap(A_GlobalAlloc,a);
    case A_LocalFree: return w_heap(A_GlobalFree,a);
    /* Guest fibers only switch at explicit scheduling points. */
    case A_InterlockedCompareExchange: {
        u32 old=rd32(p);
        if (old==a[2]) wr32(p,q);
        return old;
    }
    case A_InterlockedExchange: { u32 old=rd32(p); wr32(p,q); return old; }
    case A_InterlockedIncrement: case A_InterlockedDecrement:
        wr32(p,rd32(p)+(api==A_InterlockedIncrement ? 1u : UINT32_MAX)); return rd32(p);
    case A_InitializeCriticalSection: case A_InitializeCriticalSectionAndSpinCount:
    case A_DeleteCriticalSection: case A_EnterCriticalSection: case A_TryEnterCriticalSection:
    case A_LeaveCriticalSection: return critical(api,p);
    case A_WaitForMultipleObjects: case A_MsgWaitForMultipleObjects: return wait_many(a);
    case A_SwitchToThread: w_yield(); return 1;
    case A_GetExitCodeThread: {
        WHandle *h=w_handle(p,W_THREAD);
        if (!h) return w_error(6);
        WThread *t=h->data; wr32(q,t->done ? t->exit_code : 259); return 1;
    }
    case A_ResumeThread: {
        WHandle *h=w_handle(p,W_THREAD);
        if (!h) { w_error(6); return UINT32_MAX; }
        WThread *t=h->data; u32 old=t->suspended; if (old) --t->suspended; return old;
    }
    case A_GetSystemTimeAsFileTime: {
        u32 t=w_thread->cpu.esp-16;
        w_time(A_GetSystemTime,&t);
        u32 args[]={t,p}; return w_extended(A_SystemTimeToFileTime,args);
    }
    case A_SystemTimeToFileTime: {
        SYSTEMTIME st; FILETIME ft;
        memcpy(&st,w_ptr(p,16,0),16);
        if (!SystemTimeToFileTime(&st,&ft)) return w_error(87);
        memcpy(w_ptr(q,8,1),&ft,8); return 1;
    }
    case A_IsBadReadPtr: case A_IsBadWritePtr: return q && !w_span(p,q,api==A_IsBadWritePtr);
    case A_IsBadCodePtr: return !w_code_page(p) && (p>>28)!=9 && (p>>28)!=10;
    case A_GetConsoleCP: case A_GetConsoleOutputCP: return 437;
    case A_GetUserDefaultLCID: case A_GetUserDefaultLangID: return 0x409;
    case A_IsValidLocale: return p==0x409;
    case A_IsValidCodePage: return p==1252 || p==437 || p==65001;
    case A_EnumSystemLocalesA: { u32 text=w_string("00000409"); w_callback(p,&text,1,0); return 1; }
    case A_IsDBCSLeadByteEx: return 0;
    case A_GetCommandLineW: {
        const char *cmd=w_str(w_process(A_GetCommandLineA,a));
        u32 n=2+(u32)strlen(cmd)*2,buf=w_alloc(n);
        wide(cmd,buf,n/2); return buf;
    }
    case A_GetModuleFileNameW: {
        u32 args[]={p,w_alloc(300),300};
        if (!w_loader(A_GetModuleFileNameA,args)) return 0;
        return wide(w_str(args[1]),q,r);
    }
    case A_GetCurrentDirectoryA: return path_string(w_cwd(),q,p);
    case A_GetCurrentDirectoryW: return wide(w_cwd(),q,p);
    case A_GetWindowsDirectoryA: return path_string(GUEST_ROOT "Windows",p,q);
    case A_GetSystemDirectoryA: return path_string(GUEST_ROOT "Windows\\System32",p,q);
    case A_GetTempPathA: return path_string(GUEST_ROOT "Temp\\",q,p);
    case A_GetLogicalDrives: return w_disc_label ? 12 : 4;
    case A_GetLogicalDriveStringsA: case A_GetLogicalDriveStringsW: {
        const char *list=w_disc_label ? GUEST_ROOT "\0D:\\\0" : GUEST_ROOT "\0";
        u32 n=w_disc_label ? 8 : 4;
        if (p<=n) return n+1;
        if (!q) return w_error(87);
        if (api==A_GetLogicalDriveStringsA) memcpy(w_ptr(q,n+1,1),list,n+1);
        else for (u32 i=0;i<=n;++i) wr16(q+i*2,(u8)list[i]);
        return n;
    }
    case A_GetFileAttributesA: return attributes(p,0);
    case A_GetFileAttributesExA: return attributes(p,r);
    case A_GetFileAttributesW: { u32 s=ansi(p); return s ? attributes(s,0) : UINT32_MAX; }
    case A_CreateFileW: case A_CreateDirectoryW: case A_DeleteFileW: {
        u32 args[]={ansi(p),q,r,a[3],a[4],a[5],a[6]};
        if (!args[0]) { w_error(123); return api==A_CreateFileW ? UINT32_MAX : 0; }
        WApi fn=api==A_CreateFileW ? A_CreateFileA : api==A_DeleteFileW ? A_DeleteFileA : A_CreateDirectoryA;
        return w_journal(fn,args,w_file);
    }
    case A_SetCurrentDirectoryW: case A_SetFileAttributesW: case A_RemoveDirectoryW:
    case A_GetFullPathNameW: {
        u32 args[]={ansi(p),q,r,a[3]};
        return args[0] ? w_path_api(api,args) : w_error(123);
    }
    case A_GetDateFormatA: case A_GetTimeFormatA: {
        SYSTEMTIME t;
        u32 src=r ? r : w_thread->cpu.esp-32;
        if (!r) w_time(A_GetSystemTime,&src);
        memcpy(&t,w_ptr(src,16,0),16);
        const char *fmt=a[3] ? w_str(a[3]) : NULL;
        if (a[5]>65536) return w_error(87);
        char *dest=a[5] ? (char *)w_ptr(a[4],a[5],1) : NULL;
        int n=api==A_GetDateFormatA ? GetDateFormatA(0x409,q,&t,fmt,dest,(int)a[5]) :
            GetTimeFormatA(0x409,q,&t,fmt,dest,(int)a[5]);
        return n ? (u32)n : w_error(GetLastError());
    }
    case A_CopyFileA: return w_copy_file(api,a);
    case A_OutputDebugStringW: if (w_trace) { u32 s=ansi(p); if (s) fprintf(stderr,"%s\n",w_str(s)); } return 0;
    case A_SetErrorInfo: return q ? 0x80004001u : 0;
    case A_GetExitCodeProcess: if (p!=UINT32_MAX) return w_error(6); wr32(q,259); return 1;
    case A_DuplicateHandle: {
        WHandle *h=w_handle(q,0);
        if (!h || !a[3]) return w_error(6);
        if (!(a[6]&1)) ++h->refs;
        wr32(a[3],q); return 1;
    }
    case A_GetCPInfoExW: {
        CPINFOEXW info;
        if (!GetCPInfoExW(p ? p : 1252,q,&info)) return w_error(GetLastError());
        memcpy(w_ptr(r,sizeof info,1),&info,sizeof info); return 1;
    }
    case A_MoveFileW: {
        u32 args[]={ansi(p),ansi(q)};
        return args[0] && args[1] ? w_journal(A_MoveFileA,args,w_file) : w_error(123);
    }
    case A_FindFirstFileW: case A_FindNextFileW: {
        u32 args[]={api==A_FindFirstFileW ? ansi(p) : p,q};
        if (!args[0] && api==A_FindFirstFileW) { w_error(123); return UINT32_MAX; }
        return w_wide_find(api,args);
    }
    case A_FormatMessageW: {
        WCHAR text[2048];
        if (!(p&(FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_FROM_STRING))) return w_error(87);
        int literal=!!(p&FORMAT_MESSAGE_FROM_STRING);
        u32 flags=FORMAT_MESSAGE_IGNORE_INSERTS|(literal ? FORMAT_MESSAGE_FROM_STRING : FORMAT_MESSAGE_FROM_SYSTEM);
        u32 n=FormatMessageW(flags,literal ? w_ptr(q,2+2*length16(q),0) : NULL,r,0x409,text,2048,NULL);
        if (!n) return w_error(GetLastError());
        u32 dest=a[4];
        if (p&FORMAT_MESSAGE_ALLOCATE_BUFFER) {
            if (a[5]>65536) return w_error(8);
            u32 alloc[]={0,2*(a[5]>n ? a[5] : n+1)};
            dest=w_heap(A_GlobalAlloc,alloc); if (!dest) return 0;
            wr32(a[4],dest);
        } else if (a[5]<=n) return w_error(122);
        memcpy(w_ptr(dest,2*n+2,1),text,2*n+2); return n;
    }
    case A_FatalAppExitA: w_diagnostic("FatalAppExit",w_thread->site,1); w_finish(1);
    case A_SetLocalTime: case A_TerminateThread: return w_error(5);
    case A_MulDiv: return (u32)MulDiv((int)p,(int)q,(int)r);
    case A_lstrlenA: return p ? (u32)strlen(w_str(p)) : 0;
    case A_lstrlenW: return p ? length16(p) : 0;
    case A_lstrcmpiA: return (u32)_stricmp(w_str(p),w_str(q));
    case A_lstrcatA: case A_lstrcpyA: {
        u32 offset=api==A_lstrcatA ? (u32)strlen(w_str(p)) : 0;
        const char *s=w_str(q); u32 n=(u32)strlen(s)+1;
        memmove(w_ptr(p+offset,n,1),s,n); return p;
    }
    case A_lstrcatW: case A_lstrcpyW: {
        u32 offset=api==A_lstrcatW ? 2*length16(p) : 0,n=2+length16(q)*2;
        memmove(w_ptr(p+offset,n,1),w_ptr(q,n,0),n); return p;
    }
    case A_CharNextExA: p=q; /* fall through */
    case A_CharNextA: return p+!!rd8(p);
    case A_PtInRect: return (s32)q>=(s32)rd32(p) && (s32)q<(s32)rd32(p+8) &&
        (s32)r>=(s32)rd32(p+4) && (s32)r<(s32)rd32(p+12);
    case A_RegisterClassExA: p+=4; return w_user(A_RegisterClassA,&p);
    case A_CallWindowProcA: return w_callback(p,a+1,4,0);
    case A_SendMessageA: case A_SendMessageW: return w_send_to(p,q,r,a[3]);
    case A_GetFocus: return w_user(A_GetActiveWindow,a);
    case A_SetActiveWindow: return w_user(A_SetFocus,a);
    case A_GetDoubleClickTime: return 500;
    case A_GetCaretBlinkTime: return 530;
    case A_GetDesktopWindow: return 1;
    case A_GetKeyboardLayout: return 0x04090409;
    case A_GetWindowThreadProcessId: if (q) wr32(q,1); return w_thread->tid;
    case A_IsWindowUnicode: return w_user(api,a);
    case A_SHGetFolderPathA: return w_wide(api,a);
    case A_RegOpenKeyExA: case A_RegOpenKeyA: case A_RegCreateKeyExA:
    case A_RegQueryValueExA: case A_RegSetValueExA: case A_RegCloseKey: return w_registry(api,a);
    case A_VariantClear:
        if (rd16(p)==8) { u32 v=rd32(p+8); w_extended(A_SysFreeString,&v); }
        /* fall through */
    case A_VariantInit: memset(w_ptr(p,16,1),0,16); return 0;
    case A_VariantChangeType: case A_OleRun: case A_CreateErrorInfo: return 0x80004001u;
    case A_GetErrorInfo: if (q) wr32(q,0); return 1;
    case A_SysAllocString: case A_SysAllocStringByteLen: {
        if (!p && api==A_SysAllocString) return 0;
        u32 n=api==A_SysAllocString ? length16(p)*2 : q;
        if (n>0xffffff0) return 0;
        u32 alloc[]={64,n+6},v=w_heap(A_GlobalAlloc,alloc);
        if (!v) return 0;
        wr32(v,n); if (p && n) memcpy(w_ptr(v+4,n,1),w_ptr(p,n,0),n);
        return v+4;
    }
    case A_SysStringByteLen: return p ? rd32(p-4) : 0;
    case A_SysFreeString: if (p) { p-=4; w_heap(A_GlobalFree,&p); } return 0;
    case A_CLSIDFromString: {
        CLSID id;
        HRESULT hr=CLSIDFromString((LPCOLESTR)w_ptr(p,2+2*length16(p),0),&id);
        if (SUCCEEDED(hr)) memcpy(w_ptr(q,16,1),&id,16);
        return (u32)hr;
    }
    case A_StringFromGUID2: {
        GUID id; memcpy(&id,w_ptr(p,16,0),16);
        return r<39 ? 0 : (u32)StringFromGUID2(&id,(LPOLESTR)w_ptr(q,78,1),39);
    }
    default:
        if (w_trace) fprintf(stderr,"unsupported Win32 service %u pc=%08x\n",api,w_thread->site);
        return w_error(120);
    }
}
