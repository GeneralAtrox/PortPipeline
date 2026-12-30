#include <windows.h>
#include "w32.h"

/* RaiseException constructs PE32 records entirely on the guest stack.
 * A guest handler may continue an ordinary software exception or search
 * the next registration. Resuming a rewritten CONTEXT needs a new dispatch. */
static u32 raise_guest(const u32 *a)
{
    XbCpu *c=&w_thread->cpu;
    u32 count=a[3] ? (a[2]>15 ? 15 : a[2]) : 0,sp=c->esp;
    u32 record=sp-800,ctx=record+80,node=rd32(c->fs_base);
    c->esp=record;
    memset(w_ptr(record,800,1),0,800);
    wr32(record,a[0]); wr32(record+4,a[1]&1); wr32(record+12,rd32(sp)); wr32(record+16,count);
    if (count) memmove(w_ptr(record+20,4*count,1),w_ptr(a[3],4*count,0),4*count);
    wr32(ctx,0x10003);
    wr32(ctx+156,c->edi); wr32(ctx+160,c->esi); wr32(ctx+164,c->ebx);
    wr32(ctx+168,c->edx); wr32(ctx+172,c->ecx); wr32(ctx+176,c->eax);
    wr32(ctx+180,c->ebp); wr32(ctx+184,rd32(sp)); wr32(ctx+196,sp+20);
    while (node!=UINT32_MAX) {
        if (node<rd32(c->fs_base+8) || node>rd32(c->fs_base+4)-8 || rd32(node)<=node)
            w_fail("exception chain",node);
        u32 args[]={record,node,ctx,record+796};
        u32 disposition=w_callback(rd32(node+4),args,4,1);
        if (!disposition && !(a[1]&1)) {
            if (rd32(ctx+184)!=rd32(sp) || rd32(ctx+196)!=sp+20)
                w_fail("unsupported exception continuation",rd32(ctx+184));
            c->edi=rd32(ctx+156); c->esi=rd32(ctx+160); c->ebx=rd32(ctx+164);
            c->edx=rd32(ctx+168); c->ecx=rd32(ctx+172); c->ebp=rd32(ctx+180);
            c->esp=sp;
            return rd32(ctx+176);
        }
        if (disposition!=1) w_fail("exception disposition",disposition);
        node=rd32(node);
    }
    fprintf(stderr,"unhandled guest exception %08x flags=%u arguments=%u\n",a[0],a[1],count);
    w_diagnostic("unhandled guest exception",rd32(sp),a[0]);
    w_finish(a[0] ? a[0] : 1);
}

u32 w_os(WApi api,const u32 *a)
{
    switch (api) {
    case A_DebugBreak: w_fail("guest breakpoint",w_thread->site);
    case A_OutputDebugStringA:
        if (a[0] && w_trace) fprintf(stderr,"%s",w_str(a[0]));
        return 0;
    case A_GetStartupInfoA:
        memset(w_ptr(a[0],68,1),0,68);
        wr32(a[0],68); wr32(a[0]+44,0x100);
        for (u32 i=0;i<3;++i) {
            u32 arg=0u-10-i;
            wr32(a[0]+56+i*4,w_console(A_GetStdHandle,&arg));
        }
        return 0;
    case A_GetCurrentProcess: return UINT32_MAX;
    case A_TerminateProcess:
        if (a[0]!=UINT32_MAX) return w_error(6);
        w_finish(a[1]);
    case A_RaiseException: return raise_guest(a);
    case A_UnhandledExceptionFilter: return 1;
    case A_SetHandleCount: return a[0]>512 ? 512 : a[0];
    case A_QueryPerformanceCounter: case A_QueryPerformanceFrequency: {
        u64 value=api==A_QueryPerformanceCounter ? (u64)w_ms*1000 : 1000000;
        memcpy(w_ptr(a[0],8,1),&value,8); return 1;
    }
    case A_Sleep:
        if (a[0]) w_advance(a[0]); else w_yield();
        return 0;
    case A_FormatMessageA: {
        char text[2048];
        if (!(a[0]&(FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_FROM_STRING))) return w_error(87);
        int literal=!!(a[0]&FORMAT_MESSAGE_FROM_STRING);
        DWORD flags=FORMAT_MESSAGE_IGNORE_INSERTS | (literal ? FORMAT_MESSAGE_FROM_STRING : FORMAT_MESSAGE_FROM_SYSTEM);
        DWORD n=FormatMessageA(flags,literal ? w_str(a[1]) : NULL,a[2],0x409,text,sizeof text,NULL);
        if (!n) return w_error(GetLastError());
        u32 dest=a[4];
        if (a[0]&FORMAT_MESSAGE_ALLOCATE_BUFFER) {
            if (a[5]>65536) return w_error(8);
            dest=w_alloc(a[5]>n ? a[5] : n+1); wr32(a[4],dest);
        } else if (a[5]<=n) return w_error(122);
        memcpy(w_ptr(dest,n+1,1),text,n+1);
        return n;
    }
    case A_joyGetNumDevs: return 0;
    case A_joyGetDevCapsA: return 2;
    case A_joyGetPosEx: return 167;
    default: w_fail("OS API",api);
    }
}
