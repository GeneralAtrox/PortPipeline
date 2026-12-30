/* Mappings, allocation masks and the import table are stable throughout
   a grant. A parked call retains its original RIP and arguments. */
#include "fault.h"
#include <windows.h>

enum LaneOp {
    NONE, TLS_GET, TLS_SET, FLS_GET, FLS_SET, FLS_GET2, THREAD_ID, LAST, SET_ERROR,
    CLOCK_US, ALLOCATE, RELEASE, RESIZE, SIZE_OF, WAIT_ADDRESS, WAKE_ONE, WAKE_ALL,
    ENTER_CS, LEAVE_CS, ENTER_EX, LEAVE_EX, ENTER_SH, LEAVE_SH, TRY_CS, TRY_EX, TRY_SH
};
static u8 operation(const char *name)
{
    static const struct {const char *name;u8 op;} table[]={
        {"TlsGetValue",TLS_GET},{"TlsSetValue",TLS_SET},{"FlsGetValue",FLS_GET},
        {"FlsSetValue",FLS_SET},{"FlsGetValue2",FLS_GET2},{"GetCurrentThreadId",THREAD_ID},
        {"GetLastError",LAST},{"SetLastError",SET_ERROR},{"QueryPerformanceCounter",CLOCK_US},
        {"HeapAlloc",ALLOCATE},{"HeapFree",RELEASE},{"HeapReAlloc",RESIZE},{"HeapSize",SIZE_OF},
        {"WaitOnAddress",WAIT_ADDRESS},{"WakeByAddressSingle",WAKE_ONE},{"WakeByAddressAll",WAKE_ALL},
        {"EnterCriticalSection",ENTER_CS},{"LeaveCriticalSection",LEAVE_CS},
        {"AcquireSRWLockExclusive",ENTER_EX},{"ReleaseSRWLockExclusive",LEAVE_EX},
        {"AcquireSRWLockShared",ENTER_SH},{"ReleaseSRWLockShared",LEAVE_SH},
        {"TryEnterCriticalSection",TRY_CS},{"TryAcquireSRWLockExclusive",TRY_EX},
        {"TryAcquireSRWLockShared",TRY_SH}
    };
    for(u32 i=0;i<sizeof table/sizeof *table;i++)
        if(!strcmp(name,table[i].name)) return table[i].op;
    return NONE;
}
int w_lane_bind(Machine *m)
{
    if(w_import_log) return 1;
    u8 *ops=calloc(1ull+m->p->count+m->nlate,1);
    if(!ops) return 0;
    for(u32 i=0;i<m->p->count;i++) ops[i]=operation(m->p->imports[i].name);
    for(u32 i=0;i<m->nlate;i++) ops[m->p->count+i]=operation(m->p->late[i].name);
    m->live->imports=ops;
    return 1;
}

static SRWLOCK *stripe(Machine *m,u64 a)
{
    return (SRWLOCK *)&m->live->sync_lock[((a>>3)^(a>>13))&1023];
}

/* A sleeping worker has no native continuation. Publish the waiter in
   its existing F6 slot and leave RIP on the import for owner completion.
   Serialize compare + enrolment against wake on this address. Each key
   is published once per grant and only cleared by the parked owner. */
static int address_op(Machine *m,u8 op)
{
    X64Cpu *c=&m->cpu;
    u64 a=c->rcx,b=c->rdx,n=c->r8;
    Device *d=&m->live->owner->d;
    SRWLOCK *lock=stripe(m,a);
    if(op==WAIT_ADDRESS){
        if(!a || !b || !n || n>8 || (n&(n-1))) return 0;
        u8 *left=w_try_ptr(m,a,n,0),*right=w_try_ptr(m,b,n,0);
        if(!left || !right) return 0;
        u32 timeout=(u32)c->r9;
        AcquireSRWLockExclusive(lock);
        int changed=memcmp(left,right,n)!=0;
        if(!changed && timeout){
            Waiter *w=d->waits+m->working;
            w->until=timeout==INFINITE?BAD64:(u64)d->ms+timeout;
            _InterlockedExchange64((volatile long long *)&w->key,(long long)a);
        }
        ReleaseSRWLockExclusive(lock);
        if(!changed && timeout) return 0;
        if(!changed) m->pending_fault->error=ERROR_TIMEOUT;
        c->rax=(u32)changed;
    }else{
        AcquireSRWLockExclusive(lock);
        if(a) for(int j=0;j<=WORKERS64;j++){
            Waiter *w=d->waits+j;
            /* Other stripes can concurrently publish different keys. */
            if((u64)ReadAcquire64((volatile LONG64 *)&w->key)!=a || w->signaled || w->timed) continue;
            w->signaled=1;
            if(op==WAKE_ONE) break;
        }
        ReleaseSRWLockExclusive(lock);
        c->rax=0;
    }
    return 1;
}

/* Serialize just the guest word update. Never hold a host lock during
   guest wait, callback, scheduler handoff, or another import. The owner
   handles a marked release to preserve its handoff to a queued waiter. */
static int sync_op(Machine *m,u8 op)
{
    u64 a=m->cpu.rcx;
    int cs=op==ENTER_CS || op==LEAVE_CS || op==TRY_CS;
    int shared=op==ENTER_SH || op==LEAVE_SH || op==TRY_SH;
    if(!w_try_ptr(m,a,cs?40:8,1)) return 0;
    SRWLOCK *lock=stripe(m,a);
    AcquireSRWLockExclusive(lock);
    int done=1;
    if(op==LEAVE_CS || op==LEAVE_SH || op==LEAVE_EX){
        if(w_wanted(m,a,cs)) done=0;
        else {w_release(m,a,cs,shared);m->cpu.rax=0;}
    }else if(w_take(m,a,cs,shared)) m->cpu.rax=1;
    else if(op>=TRY_CS) m->cpu.rax=0;
    else done=0;
    ReleaseSRWLockExclusive(lock);
    return done;
}

/* One monotonic virtual clock, including the first poll after a time
   jump. Only the owner changes ms, between grants. */
static u64 tick(Device *d)
{
    volatile long long *p=(volatile long long *)&d->counter;
    u64 prior=(u64)*p;
    for(;;){
        u64 next=prior+1;
        if(next<1000ull*d->ms) next=1000ull*d->ms;
        u64 old=(u64)_InterlockedCompareExchange64(p,(long long)next,(long long)prior);
        if(old==prior) return next;
        prior=old;
    }
}

int w_lane_import(Machine *m)
{
    WLive *l=m->live;
    X64Cpu *c=&m->cpu;
    if(!l->imports) return 0;
    u64 i=(c->rip-IMPORT64)/8;
    if(i>=m->p->count){
        i=(c->rip-LATE64)/8;
        if(i>=l->owner->nlate) return 0;
        i+=m->p->count;
    }
    u8 op=l->imports[i];
    u64 a=c->rcx,b=c->rdx,n=c->r8,v=0;
    Device *d=&l->owner->d;
    u32 *err=&m->pending_fault->error;
    switch(op){
    case NONE:return 0;
    case TLS_GET:case TLS_SET:case FLS_GET:case FLS_SET:case FLS_GET2:
        v=w_local_op(m,d,op>=FLS_GET,op==TLS_SET || op==FLS_SET,op==TLS_GET || op==FLS_GET,err);
        break;
    case THREAD_ID:v=(u32)m->working+1;break;
    case LAST:v=*err;break;
    case SET_ERROR:*err=(u32)a;break;
    case CLOCK_US:
        if(!w_try_ptr(m,a,8,1)) return 0;
        PUT(a,8,tick(d));v=1;break;
    case ALLOCATE:
        v=w_heap_alloc(m,n);
        if(!v) return 0;
        break;
    case RELEASE:w_free(m,n);v=1;break;
    case SIZE_OF:v=w_heap_size(m,n);break;
    case RESIZE:
        v=w_heap_resize(m,n,c->r9,(u32)b);
        if(!v) return 0;
        break;
    case WAIT_ADDRESS:case WAKE_ONE:case WAKE_ALL:return address_op(m,op);
    default:return sync_op(m,op);
    }
    c->rax=v;
    return 1;
}
