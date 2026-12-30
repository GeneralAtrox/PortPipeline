/* Only the cooperative guest executor can dispatch guest exceptions.
 * Hardware faults with no guest address (including host arithmetic traps)
 * pass through. Guest integer division is checked in the translator. */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "w32.h"
#include "w32_loader.h"

static DWORD executor;

/* A fault in the runner itself leaves its module offsets in the log, which
 * the link map names. The heap may be what broke, so nothing here uses it. */
static void say(const char *format,...)
{
    char line[400];
    va_list args;
    va_start(args,format);
    int n=_vsnprintf_s(line,sizeof line,_TRUNCATE,format,args);
    va_end(args);
    DWORD done;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),line,(DWORD)(n<0 ? (int)strlen(line) : n),&done,NULL);
}

static void host_fault(const EXCEPTION_POINTERS *e)
{
    static LONG once;
    if (!e->ContextRecord || InterlockedExchange(&once,1)) return;
    CONTEXT c=*e->ContextRecord;
    const EXCEPTION_RECORD *r=e->ExceptionRecord;
    say("W32 host fault %08lx data=%p executor=%d target=%08x ms=%u\n",r->ExceptionCode,
        (void *)r->ExceptionInformation[1],GetCurrentThreadId()==executor,w_thread ? w_thread->target : 0,w_ms);
    for (int i=0;i<32 && c.Rip;++i) {
        HMODULE module=NULL;
        char path[MAX_PATH]="?";
        GetModuleHandleExA(6,(const char *)c.Rip,&module);
        if (module) GetModuleFileNameA(module,path,sizeof path);
        const char *name=strrchr(path,'\\');
        say("  %s+%llx\n",name ? name+1 : path,c.Rip-(DWORD64)module);
        DWORD64 base=0,frame=0;
        void *data=NULL;
        PRUNTIME_FUNCTION f=RtlLookupFunctionEntry(c.Rip,&base,NULL);
        if (f) RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,c.Rip,f,&c,&data,&frame,NULL);
        else { c.Rip=*(DWORD64 *)c.Rsp; c.Rsp+=8; }
    }
}

LONG CALLBACK w_veh(EXCEPTION_POINTERS *e)
{
    const EXCEPTION_RECORD *r=e->ExceptionRecord;
    if (r->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION || r->NumberParameters<2)
        return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t off=r->ExceptionInformation[1]-(uintptr_t)w_ram;
    if (off>=W_ARENA_BYTES || r->ExceptionInformation[0]>1 || GetCurrentThreadId()!=executor) {
        host_fault(e);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    int write=(int)r->ExceptionInformation[0];
    DWORD error=GetLastError();
    if (off<W_LIMIT && write && w_text_page[off>>12]) w_own_code((u32)off);
    if (off<W_LIMIT && (write ? w_guard_write((u32)off>>12) : w_view_fault((u32)off))) {
        SetLastError(error);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    /* Active handler3 scopes always enter the precise form. Its w_ptr
     * dispatches w_access_fault with the exact pre-instruction CPU. */
    w_fail(write ? "write fault" : "read fault",(u32)off);
}

void w_veh_install(void)
{
    executor=GetCurrentThreadId();
    if (!AddVectoredExceptionHandler(1,w_veh)) w_fail("install guest VEH",0);
}
