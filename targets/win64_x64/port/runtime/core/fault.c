/* Evidence for a guest stop: registers, recent imports and the return
   addresses still on the guest stack. Nothing here writes guest state. */
#include "fault.h"
#include <windows.h>

static int entry(Machine *m,u64 a)
{
    u64 pc=a-m->base+m->p->base;
    return w_lookup_code(m->p,pc,0)!=NULL;
}

static void trail(Machine *m,u64 at,u32 most)
{
    at&=~7ull;
    for(u32 i=0,n=0;i<4096 && n<most;i++,at+=8){
        u64 v;
        if(at<ARENA64 || at+8>m->d.brk) break;
        memcpy(&v,m->ram+(at-ARENA64),8);
        if(v-m->base<m->p->length && entry(m,v)){fprintf(stderr," %llx",v);n++;}
    }
    fprintf(stderr,"\n");
}
static void waiting(Machine *m,int id,const X64Cpu *c)
{
    const Waiter *w=m->d.waits+id;
    u64 slot=(c->rip-IMPORT64)/8;
    fprintf(stderr,"thread %d at %llx in %s (%llx %llx %llx) key %llx until %lld signaled %u:",id,c->rip,
            slot<m->p->count?m->p->imports[slot].name:"guest code",c->rcx,c->rdx,c->r8,w->key,(s64)w->until,w->signaled);
    trail(m,c->rsp,14);
}

void w_waits(Machine *m)
{
    fprintf(stderr,"W64 state at frame %u: arena %llu MB, far space %llu MB, GPU %llu MB\n",m->d.frames,
            w_committed(m)>>20,w_space_committed(m)>>20,m->gpu_size?(u64)m->gpu_size(m)>>20:0);
    waiting(m,0,&m->cpu);
    for(int i=0;i<WORKERS64;i++) if(m->d.jobs[i].handle){
        X64Cpu c;
        memcpy(&c,m->d.jobs[i].regs,sizeof m->d.jobs[i].regs);
        waiting(m,i+1,&c);
    }
    fflush(stderr);
}

/* Twenty guest seconds have passed without a frame. That is a long load, a
   deadlock or a missing wake, so say who waits for what. */
void w_stalled(Machine *m)
{
    static u32 since,frames,told,total;
    if(frames!=m->d.frames){frames=m->d.frames;since=m->d.ms;told=0;return;}
    if(told>=2 || total>=8 || m->d.ms-since<20000) return;
    told++;total++;since=m->d.ms;
    fprintf(stderr,"W64 no frame for %u ms after frame %u\n",20000*told,frames);
    w_waits(m);
}

void w_report(Machine *m)
{
    static int once;
    X64Cpu *c=&m->cpu;
    if(once++ || !m->p || !m->ram) return;
    fprintf(stderr,"worker %d rip %llx error %u\n",m->working,c->rip,
            m->d.scratch?*(u32 *)(m->ram+m->d.scratch+48-ARENA64):0);
    for(int i=0;i<16;i++) fprintf(stderr,"r%d=%llx%s",i,c->r[i],i%4==3?"\n":" ");
    fprintf(stderr,"recent:");
    for(u32 i=0;i<RECENT64;i++){
        const char *s=m->recent[(m->nrecent+i)%RECENT64];
        if(s) fprintf(stderr," %s",s);
    }
    fprintf(stderr,"\nstack:");
    trail(m,c->rsp,40);fflush(stderr);
}

/* A register frame faults as a host access violation. The host has already
   written its dump when this runs. Registers that live in host registers at
   the fault are in that dump, so the ones printed here can be older. */
static Machine *watched;
static LPTOP_LEVEL_EXCEPTION_FILTER earlier;
static LONG WINAPI unhandled(EXCEPTION_POINTERS *e)
{
    LONG result=earlier?earlier(e):EXCEPTION_EXECUTE_HANDLER;
    const EXCEPTION_RECORD *r=e->ExceptionRecord;
    if(r->ExceptionCode==EXCEPTION_ACCESS_VIOLATION && r->NumberParameters>1)
        fprintf(stderr,"W64 host fault write=%llu at %llx\n",r->ExceptionInformation[0]&1,r->ExceptionInformation[1]);
    __try{w_report(watched);}__except(EXCEPTION_EXECUTE_HANDLER){fprintf(stderr," (cut)\n");}
    fflush(stderr);
    return result;
}
void w_watch_faults(Machine *m)
{
    watched=m;
    earlier=SetUnhandledExceptionFilter(unhandled);
}
