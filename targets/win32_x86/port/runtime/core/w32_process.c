#include "w32_history.h"
#include "w32_loader.h"

void w_state_cwd(Snapshot *s);
void w_state_registry(Snapshot *s);
static u32 cmd,mode,priority=32,filter;

u32 w_process(WApi api,const u32 *a)
{
    char path[300];
    snprintf(path,sizeof path,GUEST_ROOT "%s",w_exe);
    switch (api) {
    case A_GetCommandLineA:
        if (!cmd) {
            char quoted[32768];
            snprintf(quoted,sizeof quoted,"\"%s\"%s%s",path,*w_tail ? " " : "",w_tail);
            cmd=w_string(quoted);
        }
        return cmd;
    case A_SetErrorMode: { u32 old=mode; mode=a[0]; return old; }
    case A_SetUnhandledExceptionFilter: { u32 old=filter; filter=a[0]; return old; }
    case A_GetPriorityClass: return priority;
    case A_SetPriorityClass: priority=a[1]; return 1;
    case A_GetThreadLocale: return w_thread->locale ? w_thread->locale : 0x409;
    case A_SetThreadLocale: if (a[0]!=0x409) return w_error(87); w_thread->locale=a[0]; return 1;
    case A_SetThreadPriority: case A_GetThreadPriority: {
        WHandle *h=w_handle(a[0],W_THREAD);
        WThread *t=h ? h->data : a[0]==0xfffffffe ? w_thread : NULL;
        if (!t) { w_error(6); return api==A_SetThreadPriority ? 0 : 0x7fffffff; }
        if (api==A_GetThreadPriority) return t->priority;
        t->priority=a[1]; return 1;
    }
    case A_GetCurrentThread: return 0xfffffffeu;
    case A_GetCurrentThreadId: return w_thread->tid;
    case A_GetCurrentProcessId: return 1;
    case A_GetTickCount: return w_ms;
    case A_ExitProcess: w_notify(0); w_finish(a[0]);
    case A_RtlUnwind: return w_seh(a);
    default: break;
    }
    w_fail("process API",api);
}

void w_state_process(Snapshot *s)
{
    w_state_cwd(s); w_state_registry(s);
    SAVE(cmd); SAVE(mode); SAVE(filter); SAVE(priority);
    w_state_environment(s);
}
