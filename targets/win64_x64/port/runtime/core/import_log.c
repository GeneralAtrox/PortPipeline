/* --w64-imports: one line per guest import, for finding where a start went
   wrong. Lock and heap calls are only counted. Reads guest state, writes none. */
#include "fault.h"

FILE *w_import_log;
static u32 lines,skipped;
enum { MOST=400000 };

/* Guest bytes that can be read without a fault report, up to one page. */
static const u8 *peek(Machine *m,u64 a,u64 *room)
{
    *room=4096-(a&4095);
    if(a-m->base<m->p->length && m->image_access && m->image_access[(a-m->base)>>12]) return m->image+(a-m->base);
    if(a>=ARENA64 && a<m->d.brk && (!m->d.restricted || w_permits(m,a-ARENA64,0))) return m->ram+(a-ARENA64);
    return w_space_ptr(m,a,1,0);
}
static void text(Machine *m,u64 a)
{
    u64 room=0;
    const u8 *p=a?peek(m,a,&room):NULL;
    char out[161];
    u32 n=0,step=1;
    if(!p || room<4) return;
    if(p[0]>=32 && p[0]<127 && !p[1] && !(p[3] && p[2])) step=2;
    while(n<160 && (u64)(n+1)*step<=room && p[n*step]>=32 && p[n*step]<127){out[n]=(char)p[n*step];n++;}
    out[n]=0;
    if(n>2) fprintf(w_import_log," \"%s\"",out);
}
static int quiet(const char *name)
{
    static const char *const names[]={"EnterCriticalSection","LeaveCriticalSection","HeapAlloc","HeapFree",
        "AcquireSRWLock","ReleaseSRWLock","TryAcquireSRWLock","TlsGetValue","TlsSetValue","FlsGetValue",
        "GetLastError","SetLastError","GetCurrentThreadId","QueryPerformanceCounter","InitializeCriticalSection",
        "DeleteCriticalSection","EncodePointer","DecodePointer","SwitchToThread","TryEnterCriticalSection",
        "HeapReAlloc","HeapSize","Sleep","WaitFor","InterlockedPushEntrySList"};
    for(u32 i=0;i<sizeof names/sizeof *names;i++) if(!strncmp(name,names[i],strlen(names[i]))) return 1;
    return 0;
}

/* Written before the call, because a call may stop the run or change threads. */
void w_log_import(Machine *m,const char *name)
{
    if(quiet(name)){skipped++;return;}
    if(lines++>=MOST) return;
    X64Cpu *c=&m->cpu;
    fprintf(w_import_log,"%u.%u t%d %llx %s %llx %llx %llx %llx",m->d.ms,skipped,m->working,GET(c->rsp,8),name,c->rcx,c->rdx,c->r8,c->r9);
    skipped=0;
    text(m,c->rcx);text(m,c->rdx);
    fputc('\n',w_import_log);
}
void w_log_result(Machine *m,const char *name)
{
    if(quiet(name) || lines>=MOST) return;
    fprintf(w_import_log,"    t%d = %llx (error %u)\n",m->working,m->cpu.rax,m->d.scratch?*(u32 *)(m->ram+m->d.scratch+48-ARENA64):0);
    if(m->d.ms>1000 || lines<20000) fflush(w_import_log);
}
void w_log_method(Machine *m,u32 kind,u32 slot,const u64 args[5],u64 result)
{
    if(lines++>=MOST) return;
    fprintf(w_import_log,"%u t%d %llx method %u.%u %llx %llx %llx %llx %llx -> %llx\n",m->d.ms,m->working,
            GET(m->cpu.rsp,8),kind,slot,args[0],args[1],args[2],args[3],args[4],result);
}
