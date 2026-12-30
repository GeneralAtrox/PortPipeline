/* Two virtual CPUs, one group, one NUMA node. No host timers or threads. */
#include "w64.h"
#include "tasks.h"
#include <windows.h>

static u64 fail(Machine *m,u32 err){PUT(m->d.scratch+48,4,err);return 0;}
static int thread(Machine *m,u64 handle)
{
    if(handle==W_MAIN_THREAD) return 0;
    if(handle==BAD64-1) return m->working;
    for(int j=0;j<WORKERS64;j++) if(handle && m->d.jobs[j].handle==handle) return j+1;
    return -1;
}
static u64 attributes(Machine *m,const char *name)
{
    u64 a=A(0),size=A(3);
    if(IS("InitializeProcThreadAttributeList")){
        if(!size || !U(1) || U(1)>32 || U(2)) return fail(m,87);
        u32 bytes=16+24*U(1);
        u64 cap=GET(size,8);PUT(size,8,bytes);
        if(!a || cap<bytes) return fail(m,122);
        memset(M(a,bytes),0,bytes);PUT(a,4,0x54415454);PUT(a+4,4,U(1));return 1;
    }
    if(!a || GET(a,4)!=0x54415454) return fail(m,87);
    if(IS("DeleteProcThreadAttributeList")){PUT(a,4,0);return 0;}
    u32 used=(u32)GET(a+8,4);
    if(!A(3) || !A(4) || U(1) || A(5) || A(6) || used>=GET(a+4,4) || used>=32) return fail(m,87);
    for(u32 j=0;j<used;j++) if(GET(a+16+24*j,8)==A(2)) return fail(m,ERROR_ALREADY_EXISTS);
    u64 row=a+16+24*used;
    PUT(row,8,A(2));PUT(row+8,8,A(4));PUT(row+16,8,A(3));PUT(a+8,4,used+1);return 1;
}
static u64 callback(Machine *m,Tasks *t,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("QueueUserAPC")){
        int id=thread(m,b);
        if(id<0) return fail(m,6);
        if(!a || t->count==64) return fail(m,87);
        Apc *apc=t->apc+t->count++;
        apc->target=id?m->d.jobs[id-1].handle:BAD64-1;apc->fn=a;apc->arg=c;apc->time=0;return 1;
    }
    if(IS("CreateTimerQueue")){
        for(int j=0;j<16;j++) if(!t->queues[j]) return t->queues[j]=0x75000000u+(++t->serial);
        return fail(m,8);
    }
    int reg=IS("RegisterWaitForSingleObject"),add=reg || IS("CreateTimerQueueTimer");
    int unregister=IS("UnregisterWait") || IS("UnregisterWaitEx");
    if(add){
        if(!a || !c) return fail(m,87);
        if(reg){
            if(b<ARENA64 || b>m->d.brk-8) return fail(m,6);
        }else if(b){
            int j=0;while(j<16 && t->queues[j]!=b) j++;
            if(j==16) return fail(m,6);
        }
        for(int j=0;j<64;j++){
            Callback *v=t->calls+j;
            if(v->handle) continue;
            v->handle=0x76000000u+(++t->serial);
            v->queue=reg?0:b;v->event=reg?b:0;v->fn=c;v->arg=A(3);
            v->period=reg?U(4):U(5);v->once=reg?!!(U(5)&WT_EXECUTEONLYONCE):!U(5);
            v->due=U(4)==INFINITE?BAD64:(u64)m->d.ms+U(4);
            PUT(a,8,v->handle);return 1;
        }
        return fail(m,8);
    }
    for(int j=0;j<64;j++){
        Callback *v=t->calls+j;
        if(!v->handle || v->handle!=(unregister?a:b) || unregister!=!!v->event ||
           (!unregister && v->queue!=a)) continue;
        if(IS("ChangeTimerQueueTimer")){
            v->due=U(2)==INFINITE?BAD64:(u64)m->d.ms+U(2);
            v->period=U(3);v->once=!U(3);return 1;
        }
        u64 event=IS("UnregisterWait")?0:unregister?b:c;
        if(event && event!=BAD64 && (event<ARENA64 || event>m->d.brk-8)) return fail(m,6);
        memset(v,0,sizeof *v);
        if(event && event!=BAD64) PUT(event,4,1);
        return 1;
    }
    return fail(m,6);
}
static u64 signal_wait(Machine *m)
{
    u64 a=A(0),b=A(1);
    if(a<ARENA64 || a>m->d.brk-8 || b<ARENA64 || b>m->d.brk-8){fail(m,6);return BAD64;}
    if(!m->working || !m->d.jobs[m->working-1].deadline){
        if(GET(a+4,4)==2){
            if(GET(a,4)>=GET(a+8,4)){fail(m,298);return BAD64;}
            PUT(a,4,GET(a,4)+1);
        }else if(GET(a+4,4)==3){if(!w_extra(m,"ReleaseMutex")) return BAD64;}
        else PUT(a,4,1);
    }
    X64Cpu *cpu=&m->cpu;
    u64 timeout=U(2),alert=U(3),save=cpu->r8;
    cpu->rcx=b;cpu->rdx=timeout;cpu->r8=alert;
    u64 result=w_extra(m,"WaitForSingleObjectEx");
    cpu->rcx=a;cpu->rdx=b;cpu->r8=save;return result;
}
static u64 deadline(Machine *m,u64 ptr)
{
    if(!ptr) return BAD64;
    u64 stamp=GET(ptr,8),now=133444736000000000ull+10*w_clock_us(&m->d);
    u64 ticks=(s64)stamp<0?0-stamp:stamp>now?stamp-now:0;
    return m->d.ms+(ticks+9999)/10000;
}

static u64 pool_service(Machine *m,Tasks *t,const char *name)
{
    u64 h=A(0);
    int wait=strstr(name,"poolWait")!=NULL;
    if(!strncmp(name,"Create",6)){
        if(!h) return fail(m,87);
        for(int i=0;i<64;i++){
            Pool *p=t->pool+i;
            if(p->handle) continue;
            p->handle=0x77000000u+(++t->serial);
            p->fn=h;p->arg=A(1);p->wait=(u32)wait;p->due=BAD64;
            return p->handle;
        }
        return fail(m,8);
    }
    for(int i=0;i<64;i++){
        Pool *p=t->pool+i;
        if(!h || p->handle!=h || p->closing || p->wait!=(u32)wait) continue;
        if(!strncmp(name,"Close",5)){
            if(p->worker) p->closing=1;
            else memset(p,0,sizeof *p);
        }else if(IS("WaitForThreadpoolTimerCallbacks")){
            /* Wait only for the outstanding submission. An armed future
               period is independent of cancellation of pending callbacks. */
            u64 worker=p->worker;
            if(!worker) return 0;
            for(int k=0;k<WORKERS64;k++){
                Worker *job=m->d.jobs+k;
                if(job->handle!=worker) continue;
                if(U(1) && !job->attached){
                    memset(job->regs+offsetof(X64Cpu,rip),0,8);
                }
                if(m->working){m->yielded=3;return 0;}
                while(!m->stopped && p->worker==worker) w_block(m);
                break;
            }
        }else if(wait){
            p->event=A(1);p->due=p->event?deadline(m,A(2)):BAD64;
        }else{
            p->due=deadline(m,A(1));p->period=A(1)?U(2):0;
        }
        return 0;
    }
    return fail(m,6);
}

u64 w_scheduling(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(strstr(name,"ProcThreadAttribute")) return attributes(m,name);
    if(IS("FlushProcessWriteBuffers")) return 0; /* serialized guest */
    if(IS("QueryDepthSList")) return a?GET(a,2):0;
    if(IS("SignalObjectAndWait")) return signal_wait(m);
    if(IS("CreateSemaphoreExW")) return A(4)?fail(m,87):w_extra(m,"CreateSemaphoreW");
    if(IS("CreateEventExW")){
        if(c&~3ull) return fail(m,87);
        u64 h=w_alloc(m,8);
        if(!h) return fail(m,8);
        PUT(h,4,!!(c&2));PUT(h+4,4,c&1);
        return w_named(m,h,b,1,1);
    }
    if(IS("OpenEventA") || IS("OpenEventW") || IS("OpenSemaphoreW") || IS("OpenMutexW"))
        return c?w_named(m,0,c,IS("OpenMutexW")?3:IS("OpenSemaphoreW")?2:1,!IS("OpenEventA")):fail(m,87);
    if(IS("CreateWaitableTimerA") || IS("CreateWaitableTimerExW")){
        if(IS("CreateWaitableTimerExW")) m->cpu.rdx=c&1;
        u64 h=w_async(m,"CreateWaitableTimerW");m->cpu.rdx=b;return h;
    }
    if(IS("SetWaitableTimerEx")) return w_async(m,"SetWaitableTimer");
    if(IS("GetCurrentProcessorNumberEx")){
        if(a) PUT(a,4,w_threads(m,"GetCurrentProcessorNumber")<<16);
        return 0;
    }
    if(IS("GetNumaHighestNodeNumber") || IS("QueryUnbiasedInterruptTime")){
        if(!a) return fail(m,87);
        if(IS("QueryUnbiasedInterruptTime")) PUT(a,8,10*w_clock_us(&m->d));
        else PUT(a,4,0);
        return 1;
    }
    if(IS("GetNumaNodeProcessorMask") || IS("GetNumaNodeProcessorMaskEx")){
        if((u16)a || !b) return fail(m,87);
        PUT(b,8,3);if(IS("GetNumaNodeProcessorMaskEx")) PUT(b+8,8,0);
        return 1;
    }
    if(IS("GetNumaProcessorNode") || IS("GetNumaProcessorNodeEx")){
        int ex=IS("GetNumaProcessorNodeEx");
        if(!b || (ex?(!a || GET(a,2) || GET(a+2,1)>1):((u8)a>1))) return fail(m,87);
        PUT(b,ex?2:1,0);return 1;
    }
    if(IS("GetThreadId") || IS("GetThreadIdealProcessorEx") || IS("GetThreadTimes")){
        int id=thread(m,a);
        if(id<0) return fail(m,6);
        if(IS("GetThreadId")) return (u32)id+1;
        if(!b) return fail(m,87);
        if(IS("GetThreadIdealProcessorEx")){
            PUT(b,4,(id?m->d.jobs[id-1].ideal:m->d.main_ideal)<<16);return 1;
        }
        if(!c || !d || !A(4)) return fail(m,87);
        PUT(b,8,133444736000000000ull);PUT(c,8,0);PUT(d,8,0);PUT(A(4),8,10000ull*m->d.ms);return 1;
    }
    if(IS("GetSystemTimes")){
        if(a) PUT(a,8,10000ull*m->d.ms);
        if(b) PUT(b,8,10000ull*m->d.ms);
        if(c) PUT(c,8,10000ull*m->d.ms);
        return 1;
    }
    if(IS("IsProcessInJob")){
        if(a!=BAD64 || b || !c) return fail(m,6);
        PUT(c,4,0);return 1;
    }
    if(IS("QueryInformationJobObject")) return fail(m,a?6:ERROR_ACCESS_DENIED);
    Tasks *t=tasks(m,1);
    if(!t) return fail(m,8);
    if(strstr(name,"Threadpool")) return pool_service(m,t,name);
    if(IS("SetThreadErrorMode")){
        if(U(0)&~0x8003u) return fail(m,87);
        if(b) PUT(b,4,t->mode[m->working]);
        t->mode[m->working]=U(0);return 1;
    }
    if(IS("SetThreadStackGuarantee")){
        if(!a) return fail(m,87);
        u32 n=(u32)GET(a,4),*old=t->guarantee+m->working;
        if(n>=GET(m->cpu.gs_base+8,8)-GET(m->cpu.gs_base+16,8)) return fail(m,87);
        PUT(a,4,*old);if(n>*old) *old=(n+4095)&~4095u;
        return 1;
    }
    if(IS("GetPriorityClass") || IS("SetPriorityClass")){
        if(a!=BAD64) return fail(m,6);
        if(IS("GetPriorityClass")) return t->priority?t->priority:NORMAL_PRIORITY_CLASS;
        if(!b || (b&(b-1)) || !(b&0xc1e0)) return fail(m,87);
        t->priority=U(1);return 1;
    }
    return callback(m,t,name);
}
