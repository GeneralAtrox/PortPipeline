/* All scheduling state is guest memory or part of Device, including the
   pending wakeup between releasing a lock and reacquiring it. */
#include "w64.h"
#include "pacing.h"
#include <windows.h>
#include <tlhelp32.h>

/* Fixed-size thread snapshots in the reserved main TEB extension. A cursor
   iterates the IDs present at capture, even if a worker subsequently exits. */
u64 w_thread_list(Machine *m,const char *name)
{
    u64 table=W_MAIN_THREAD+32,err=m->d.scratch+48;
    int create=IS("CreateToolhelp32Snapshot");
    for(u32 i=0;i<16;i++){
        u64 token=0x65000000u+i,slot=table+8*i;
        u64 mask=GET(slot,8)&0x00ffffffffffffffull; /* High byte holds the cursor. */
        if(create){
            if(mask) continue;
            mask=1;
            for(int j=0;j<WORKERS64;j++) if(m->d.jobs[j].handle) mask|=2ull<<j;
            PUT(slot,8,mask);return token;
        }
        if(!mask || A(0)!=token) continue;
        if(IS("CloseHandle")){PUT(slot,8,0);return 1;}
        THREADENTRY32 row={0};
        u64 dest=A(1);
        if(!w_try_ptr(m,dest,sizeof row,1) || GET(dest,4)<sizeof row){PUT(err,4,24);return 0;}
        u32 j=IS("Thread32First")?0:(u32)GET(slot+7,1);
        while(j<=WORKERS64 && !(mask&(1ull<<j))) ++j;
        if(j>WORKERS64){PUT(err,4,ERROR_NO_MORE_FILES);return 0;}
        row.dwSize=sizeof row;row.th32ThreadID=j+1;row.th32OwnerProcessID=1;row.tpBasePri=8;
        memcpy(M(dest,sizeof row),&row,sizeof row);
        PUT(slot+7,1,j+1);return 1;
    }
    PUT(err,4,create?8:6);return create?BAD64:0;
}

/* GC probes see only the parked guest registers. A worker's saved PC is
   the next dispatch, including a pending wait, not a host return address. */
static u64 context(Machine *m,Worker *job,u64 out,int set)
{
    u64 err=m->d.scratch+48;
    if(job?!job->suspended:(!m->parked_main || !m->main_suspend)){
        PUT(err,4,ERROR_NOT_READY);return 0;
    }
    if(!w_try_ptr(m,out,sizeof(CONTEXT),!set)){PUT(err,4,ERROR_NOACCESS);return 0;}
    u32 flags=(u32)GET(out+48,4);
    if((flags&0xff0000)!=CONTEXT_AMD64 || !(flags&31)){PUT(err,4,87);return 0;}
    X64Cpu c;
    if(job) memcpy(&c,job->regs,sizeof job->regs);
    else c=*m->parked_main;
    if(set){
        /* Validate the entire update before touching a saved register bank.
           An active main syscall still owns its return address and arguments. */
        if(flags&16) for(u32 i=0;i<6;i++) if(GET(out+72+8*i,8)){
            PUT(err,4,ERROR_NOT_SUPPORTED);return 0;
        }
        if(flags&~(CONTEXT_AMD64|31u)){PUT(err,4,ERROR_NOT_SUPPORTED);return 0;}
        if(flags&1){
            u64 ip=GET(out+248,8),sp=GET(out+152,8);
            u64 low=GET(c.gs_base+16,8),high=GET(c.gs_base+8,8);
            if((ip!=c.rip && !w_lookup_code(m->p,ip-m->base+m->p->base,0)) ||
               sp<low || sp>=high || !w_try_ptr(m,sp,8,1) ||
               ((!job || m->d.waits[1+(job-m->d.jobs)].key) && (ip!=c.rip || sp!=c.rsp))){
                PUT(err,4,ERROR_INVALID_PARAMETER);return 0;
            }
            c.rip=ip;c.rsp=sp;c.flags=(c.flags&~0xcd5u)|((u32)GET(out+68,4)&0xcd5u)|2u;
        }
        if(flags&2) for(u32 i=0;i<16;i++) if(i!=4) c.r[i]=GET(out+120+8*i,8);
        if(flags&8){
            u32 mx=(u32)GET(out+52,4);
            if(mx>65535){PUT(err,4,87);return 0;}
            c.fp.mxcsr=mx;
            for(u32 i=0;i<16;i++) memcpy(&c.ymm[i],R(out+416+16*i,16),16);
        }
        if(job) memcpy(job->regs,&c,sizeof job->regs);
        else memcpy(m->parked_main,&c,offsetof(X64Cpu,context));
        return 1;
    }
    if(flags&1){
        PUT(out+56,2,0x33);PUT(out+66,2,0x2b);PUT(out+68,4,c.flags);
        PUT(out+152,8,c.rsp);PUT(out+248,8,c.rip);
    }
    if(flags&2) for(u32 i=0;i<16;i++) if(i!=4) PUT(out+120+8*i,8,c.r[i]);
    if(flags&4) for(u32 i=0;i<4;i++) PUT(out+58+2*i,2,i==2?0x53:0x2b);
    if(flags&8){
        PUT(out+52,4,c.fp.mxcsr);
        memset(M(out+256,512),0,512);PUT(out+256,2,c.fp.fcw);PUT(out+280,4,c.fp.mxcsr);
        for(u32 i=0;i<16;i++) memcpy(M(out+416+16*i,16),&c.ymm[i],16);
    }
    if(flags&16) memset(M(out+72,48),0,48);
    return 1;
}

/* A blocked thread leaves its mark in the lock: a waiter in a critical
   section's LockCount, a spare bit in a slim lock. */
#define WAITED ((u64)(u32)-6)
#define WANTED (1ull<<62)
int w_take(Machine *m,u64 a,int cs,int shared)
{
    u64 id=(u32)m->working+1;
    if(cs){
        u64 owner=GET(a+16,8);
        if(owner && owner!=id) return 0;
        PUT(a+16,8,id);PUT(a+12,4,GET(a+12,4)+1);return 1;
    }
    u64 v=GET(a,8),want=v&WANTED;
    v-=want;
    if(v && (!shared || (v&1))) return 0;
    PUT(a,8,(shared?v+2:1)|want);return 1;
}
void w_release(Machine *m,u64 a,int cs,int shared)
{
    if(cs){
        if(GET(a+16,8)!=(u32)m->working+1) return;
        u32 n=(u32)GET(a+12,4)-1;
        PUT(a+12,4,n);if(!n) PUT(a+16,8,0);
    }else{
        u64 v=shared?GET(a,8)-2:0;
        PUT(a,8,v==WANTED?0:v);
    }
}
int w_wanted(Machine *m,u64 a,int cs)
{
    return cs?GET(a+8,4)==WAITED:(GET(a,8)&WANTED)!=0;
}
void w_leave(Machine *m,u64 a,int cs,int shared)
{
    int want=w_wanted(m,a,cs);
    w_release(m,a,cs,shared);
    if(!want || (cs?GET(a+16,8):GET(a,8))) return;
    if(cs) PUT(a+8,4,-1);
    if(m->working) m->yielded=4;
    else w_schedule(m,128);
}
static int retry(Machine *m)
{
    if(m->working){m->yielded=3;return 0;}
    w_block(m);return !m->stopped;
}
static u64 sleep_on(Machine *m,int address,int cs)
{
    u64 a=A(0),b=A(1),n=A(2);
    int shared=!cs && !address && (U(3)&1);
    Waiter *w=m->d.waits+m->working;
    if(!w->key){
        u32 timeout=address?U(3):U(2);
        if(address){
            if(!a || !b || !n || n>8 || (n&(n-1))){PUT(m->d.scratch+48,4,87);return 0;}
            if(!w_try_ptr(m,a,n,0) || !w_try_ptr(m,b,n,0)){PUT(m->d.scratch+48,4,998);return 0;}
            if(memcmp(R(a,n),R(b,n),n)) return 1;
        }else{
            if(!w_try_ptr(m,a,8,1) || !w_try_ptr(m,b,cs?40:8,1) || (!cs && U(3)>1)){
                PUT(m->d.scratch+48,4,87);return 0;
            }
            w_release(m,b,cs,shared);
        }
        w->key=a;w->until=timeout==INFINITE?BAD64:(u64)m->d.ms+timeout;
    }
    do{
        if(!w->signaled && m->d.ms>=w->until) w->timed=1;
        if((w->timed || w->signaled) && (address || w_take(m,b,cs,shared))){
            u32 ok=!w->timed;
            memset(w,0,sizeof *w);
            if(!ok) PUT(m->d.scratch+48,4,ERROR_TIMEOUT);
            return ok;
        }
    }while(retry(m));
    return 0;
}
u64 w_threads(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    int cs=strstr(name,"CriticalSection")!=NULL;
    if(!strncmp(name,"Initialize",10) || IS("DeleteCriticalSection")){
        memset(M(a,cs?40:8),0,cs?40:8);
        if(cs && !IS("DeleteCriticalSection")){
            PUT(a+8,4,-1);
            if(!IS("InitializeCriticalSection")) PUT(a+32,8,U(1));
        }
        return 1;
    }
    if(!strncmp(name,"Wake",4)){
        if(!a) return 0;
        for(int j=0;j<=WORKERS64;j++){
            Waiter *w=m->d.waits+j;
            if(w->key!=a || w->signaled || w->timed) continue;
            w->signaled=1;
            if(!strstr(name,"All")) break;
        }
        return 0;
    }
    if(IS("WaitOnAddress") || strstr(name,"ConditionVariable"))
        return sleep_on(m,IS("WaitOnAddress"),IS("SleepConditionVariableCS"));
    if(cs || strstr(name,"SRWLock")){
        int shared=strstr(name,"Shared")!=NULL;
        if(IS("LeaveCriticalSection") || !strncmp(name,"Release",7)){
            w_leave(m,a,cs,shared);return 0;
        }
        while(!w_take(m,a,cs,shared)){
            if(!strncmp(name,"Try",3)) return 0;
            if(cs) PUT(a+8,4,WAITED); else PUT(a,8,GET(a,8)|WANTED);
            if(!retry(m)) return 0;
        }
        return 1;
    }
    u32 process=m->d.affinity?m->d.affinity:3;
    if(IS("GetProcessAffinityMask")){
        if(a!=BAD64 || !b || !A(2)){PUT(m->d.scratch+48,4,87);return 0;}
        PUT(b,8,process);PUT(A(2),8,3);return 1;
    }
    if(IS("SetProcessAffinityMask")){
        if(a!=BAD64 || !b || b>3){PUT(m->d.scratch+48,4,87);return 0;}
        m->d.main_affinity=m->d.affinity=(u32)b;
        for(int i=0;i<WORKERS64;i++) m->d.jobs[i].affinity=(u32)b;
        return 1;
    }
    if(IS("OpenThread")){
        u32 id=U(2);
        if(id==1) return W_MAIN_THREAD;
        if(id>=2 && id<WORKERS64+2 && m->d.jobs[id-2].handle) return m->d.jobs[id-2].handle;
        PUT(m->d.scratch+48,4,ERROR_INVALID_PARAMETER);return 0;
    }
    if(IS("GetCurrentProcessorNumber")) a=BAD64-1;
    Worker *job=NULL;
    if(a==BAD64-1){
        if(m->working) job=m->d.jobs+m->working-1;
    }else if(a!=W_MAIN_THREAD){
        for(int i=0;i<WORKERS64;i++) if(a && m->d.jobs[i].handle==a) job=m->d.jobs+i;
        if(!job){
            PUT(m->d.scratch+48,4,ERROR_INVALID_HANDLE);
            if(IS("SetThreadDescription") || IS("GetThreadDescription")) return 0x80070006;
            if(IS("GetThreadContext") || IS("SetThreadContext")) return 0;
            return IS("SetThreadPriority") || IS("SetThreadAffinityMask") ||
                   IS("GetThreadGroupAffinity") || IS("SetThreadGroupAffinity") || IS("SetThreadSelectedCpuSets")?0:BAD64;
        }
    }
    if(IS("GetThreadContext") || IS("SetThreadContext")) return context(m,job,b,IS("SetThreadContext"));
    u32 *mask=job?&job->affinity:&m->d.main_affinity;
    u32 *ideal=job?&job->ideal:&m->d.main_ideal;
    u32 allowed=*mask?*mask:process;
    /* CPU sets are preferences. Group affinity remains the hard mask.
       A live worker's exit-code field is unused until termination. */
    u64 selected=job?job->handle+12:m->d.scratch+400;
    if(IS("GetCurrentProcessorNumber")){
        u32 preferred=allowed&(u32)GET(selected,4);
        if(preferred) allowed=preferred;
        return allowed==3?*ideal:allowed-1;
    }
    if(IS("SetThreadSelectedCpuSets")){
        u32 n=U(2),bits=0;
        if(n>2 || (n && !b)){PUT(m->d.scratch+48,4,87);return 0;}
        for(u32 i=0;i<n;i++){
            u32 index=(u32)GET(b+4*i,4)-256;
            if(index>=2){PUT(m->d.scratch+48,4,87);return 0;}
            bits|=1u<<index;
        }
        if(bits&~process){PUT(m->d.scratch+48,4,87);return 0;}
        PUT(selected,4,bits);return 1;
    }
    if(IS("GetThreadGroupAffinity")){
        if(!b){PUT(m->d.scratch+48,4,87);return 0;}
        PUT(b,8,allowed);PUT(b+8,8,0);return 1;
    }
    if(IS("SetThreadGroupAffinity")){
        u64 next=b?GET(b,8):0;
        if(!next || (next&~(u64)process) || GET(b+8,8)){PUT(m->d.scratch+48,4,87);return 0;}
        if(A(2)){PUT(A(2),8,allowed);PUT(A(2)+8,8,0);}
        *mask=(u32)next;return 1;
    }
    if(IS("SetThreadAffinityMask")){
        if(!b || (b&~(u64)process)){PUT(m->d.scratch+48,4,87);return 0;}
        *mask=(u32)b;return allowed;
    }
    if(IS("SetThreadIdealProcessor")){
        u32 old=*ideal;
        if(U(1)==MAXIMUM_PROCESSORS) return old;
        if(U(1)>1){PUT(m->d.scratch+48,4,87);return BAD64;}
        *ideal=U(1);return old;
    }
    if(IS("GetThreadDescription")){
        u64 p=job?job->description:m->d.main_description;
        if(!b) return 0x80070057;
        const wchar_t *s=p?w_wide(m,p):L"";
        u64 copy=w_copy(m,s,2*(wcslen(s)+1));
        PUT(b,8,copy);return copy?0:0x8007000e;
    }
    if(IS("SetThreadDescription")){
        u64 *p=job?&job->description:&m->d.main_description;
        if(!b) return 0x80070057;
        const wchar_t *s=w_wide(m,b);
        u64 copy=w_copy(m,s,2*(wcslen(s)+1));
        if(!copy) return 0x8007000e;
        w_free(m,*p);*p=copy;return 0;
    }
    s32 *priority=job?&job->priority:&m->d.main_priority;
    if(IS("SetThreadPriority")){*priority=(s32)b;return 1;}
    if(IS("GetThreadPriority")) return (u32)*priority;
    if((job && m->working && job==m->d.jobs+m->working-1) || (!job && !m->parked_main)){
        PUT(m->d.scratch+48,4,ERROR_NOT_SUPPORTED);return BAD64;
    }
    u32 *count=job?&job->suspended:&m->main_suspend;
    u32 old=*count;
    if(IS("SuspendThread")){
        if(old>=127){PUT(m->d.scratch+48,4,ERROR_SIGNAL_REFUSED);return BAD64;}
        ++*count;
    }else if(old) --*count;
    return old;
}

static void destroy_value(Machine *m,u64 teb,u32 i)
{
    u64 addr=teb+0x1800+8*i,fn=m->d.destructors[i],v=GET(addr,8);
    PUT(addr,8,0);
    if(fn && v) w_call(m,fn,v,0,0,0);
}
void w_detach(Machine *m)
{
    for(u32 i=1;i<64;i++) if(m->d.fls_mask&(1ull<<i)) destroy_value(m,m->cpu.gs_base,i);
}
u64 w_local(Machine *m,const char *name)
{
    int fiber=name[0]=='F';
    u64 *mask=fiber?&m->d.fls_mask:&m->d.tls_mask;
    u64 base=fiber?0x1800:0x1480,err=m->d.scratch+48;
    if(!strcmp(name+3,"Alloc")){
        for(u32 i=1;i<64;i++) if(!(*mask&(1ull<<i))){
            *mask|=1ull<<i;
            if(fiber) m->d.destructors[i]=A(0);
            return i;
        }
        PUT(err,4,ERROR_NO_MORE_ITEMS);return BAD64;
    }
    if(IS("FlsGetValue2")) return w_local_value(m,1,0,0);
    if(!strcmp(name+3,"GetValue")) return w_local_value(m,fiber,0,1);
    if(!strcmp(name+3,"SetValue")) return w_local_value(m,fiber,1,0);
    u32 i=U(0);
    if(i>=64 || !(*mask&(1ull<<i))){PUT(err,4,87);return 0;}
    for(int j=0;j<=WORKERS64;j++){
        Worker *job=j?m->d.jobs+j-1:NULL;
        if(job && !job->handle) continue;
        u64 teb=job?job->teb:STACK64;
        if(fiber) destroy_value(m,teb,i);
        else PUT(teb+base+8*i,8,0);
    }
    *mask&=~(1ull<<i);
    return 1;
}
