/* The owner manages SDL, audio, VM and GPU lifetimes. Workers can service
   bounded imports against stable mappings during a translated grant.
   No service locks cross a grant or a wait. All entry/exit notifications,
   F6 operations and thread-context edits run with the entire cohort parked. */
#include "fault.h"
#include "pacing.h"
#include <windows.h>
#include <process.h>

typedef struct WLane {
    Machine view;
    WPendingFault fault;
    HANDLE start,done,thread;
    u32 budget,used;
} WLane;

int w_live_option(int argc,char **argv)
{
    int requested=-1,locked=0,script=0;
    for(int i=1;i<argc;i++){
        const char *a=argv[i];
        if(!strcmp(a,"--mt-live")){
            if(++i==argc) return -1;
            if(!strcmp(argv[i],"on")) requested=1;
            else if(!strcmp(argv[i],"off")) requested=0;
            else return -1;
        }else if(!strcmp(a,"--record") || !strcmp(a,"--replay") || !strcmp(a,"--w64-trace"))
            locked=1;
        else if(!strcmp(a,"--headless") || !strcmp(a,"--w64-verify") || !strcmp(a,"--w64-route") ||
                (!strcmp(a,"--fixed-clock") && i+1<argc && strcmp(argv[i+1],"0"))) script=1;
    }
    return !locked && (requested<0?!script:requested);
}

static int code(const Machine *m,u64 pc)
{
    return pc-m->base<m->p->length;
}

/* Unrecognized or blocking imports retain their original RIP and arguments.
   A fault unwinds only this thread's SEH scope. The owner delivers it
   after all other threads have checked in. */
static void execute(WLane *lane)
{
    Machine *m=&lane->view;
    X64Cpu *c=&m->cpu;
    u32 used=0;
    while(used<lane->budget && c->rip && !c->trap && !lane->fault.code){
        u64 pc=c->rip;
        if(code(m,pc)){
            used+=w_advance(m,lane->budget-used);
        }else if(!(pc&7) && (pc-DX12PROC<1024 ?
                m->live->record && m->live->record(m) : w_lane_import(m))){
            c->rip=xpop(c,8);used++;
        }else break;
    }
    lane->used=used;
}
static unsigned __stdcall worker(void *arg)
{
    WLane *lane=arg;
    for(;;){
        if(WaitForSingleObject(lane->start,INFINITE)!=WAIT_OBJECT_0) abort();
        if(!lane->budget) return 0;
        execute(lane);
        if(!SetEvent(lane->done)) abort();
    }
}
static void close_live(Machine *m)
{
    WLive *live=m->live;
    for(int i=0;i<=WORKERS64;i++){
        WLane *lane=live->lane[i];
        if(!lane) continue;
        if(lane->thread){
            lane->budget=0;
            if(!SetEvent(lane->start) || WaitForSingleObject(lane->thread,INFINITE)!=WAIT_OBJECT_0) abort();
            CloseHandle(lane->thread);
        }
        if(lane->done) CloseHandle(lane->done);
        if(lane->start) CloseHandle(lane->start);
        free(lane->view.sites);free(lane->view.dispatch_cache);
        _aligned_free(lane);
    }
    free(live->imports);free(live);m->live=NULL;
}
int w_live_open(Machine *m,void (*idle)(u32))
{
    if(m->live) return 1;
    m->live=calloc(1,sizeof *m->live);
    if(!m->live) return 0;
    m->live->owner=m;
    if(!w_lane_bind(m)){close_live(m);return 0;}
    m->live->idle=idle;
    m->live->close=close_live;m->live->run=w_live_run;
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);m->live->frequency=(u64)hz.QuadPart;
    return 1;
}
/* Timed waits must expire even if a different worker stays CPU bound.
   Never count the same interval twice when a frame already moved time on.
   A restore invalidates the host anchor, including on backwards seeks. */
static void advance_clock(Machine *m)
{
    WLive *l=m->live;
    LARGE_INTEGER stamp;
    QueryPerformanceCounter(&stamp);
    u64 now=(u64)stamp.QuadPart;
    if(!l->clock_start || l->generation!=m->generation || l->clock_ms!=m->d.ms){
        l->clock_start=now;l->generation=m->generation;l->clock_ms=m->d.ms;
    }
    u32 elapsed=(u32)((now-l->clock_start)*1000/l->frequency);
    if(elapsed){
        l->clock_start+=elapsed*l->frequency/1000;
        m->d.ms+=elapsed;l->clock_ms=m->d.ms;
    }
}

static WLane *get_lane(Machine *m,int index)
{
    WLane *lane=m->live->lane[index];
    if(lane) return lane;
    /* X64Cpu contains __m256i. The CRT heap only promises 16 bytes. */
    lane=_aligned_malloc(sizeof *lane,__alignof(WLane));
    if(!lane) return NULL;
    memset(lane,0,sizeof *lane);
    m->live->lane[index]=lane;
    Machine *v=&lane->view;
    v->p=m->p;v->base=m->base;v->host=m->host;v->capacity=m->capacity;
    v->image=m->image;v->image_access=m->image_access;v->ram=m->ram;
    v->permissions=m->permissions;v->live=m->live;v->pending_fault=&lane->fault;
    v->dispatch_cache=calloc(1u<<DISPATCH_BITS,sizeof *v->dispatch_cache);
    if(m->sites) v->sites=calloc(W64_SITES,sizeof *v->sites);
    if(index){
        lane->start=CreateEventW(NULL,FALSE,FALSE,NULL);
        lane->done=CreateEventW(NULL,FALSE,FALSE,NULL);
        if(!lane->start || !lane->done) return NULL;
        lane->thread=(HANDLE)_beginthreadex(NULL,0,worker,lane,0,NULL);
        if(!lane->thread) return NULL;
    }
    return lane;
}
static void prepare(Machine *m,WLane *lane,int index,u32 budget)
{
    Machine *v=&lane->view;
    v->cpu=m->cpu;
    if(index) memcpy(&v->cpu,m->d.jobs[index-1].regs,offsetof(X64Cpu,context));
    v->cpu.context=v;
    v->working=index;
    v->generation=m->generation;v->unsealed=m->unsealed;
    v->dirty_pages=m->dirty_pages;v->vspace=m->vspace;
    v->d.restricted=m->d.restricted;v->d.brk=m->d.brk;
    v->d.scratch=m->d.scratch;v->gpu=m->gpu;v->gpu_io=m->gpu_io;v->dx12_service=m->dx12_service;
    memset(&lane->fault,0,sizeof lane->fault);
    lane->fault.error=index?m->d.jobs[index-1].error:(u32)GET(m->d.scratch+48,4);
    lane->budget=budget;
}
static void deliver(Machine *m,WPendingFault f)
{
    if(f.length) f.code=w_page_fault(m,f.va,f.length,(int)f.access,&f.va);
    if(f.code) w_hardware(m,f.code,f.va,f.access);
}
static int ready(Machine *m,int i)
{
    Worker *job=m->d.jobs+i;
    const Waiter *w=m->d.waits+i+1;
    return !(m->live->parked&(1ull<<i)) && job->handle && !job->suspended && job->wake<=m->d.ms &&
        (!w->key || w->signaled || w->timed || m->d.ms>=w->until);
}
static u64 job_pc(const Worker *job)
{
    u64 pc;
    memcpy(&pc,job->regs+offsetof(X64Cpu,rip),8);
    return pc;
}

/* Service requests are continuations, never sleeping native C stacks. An
   unsatisfied wait leaves its RIP at the import. The worker stays asleep on
   start until the owner has consumed the wake or reacquired the guest lock. */
static u32 services(Machine *m)
{
    u32 busy=0;
    int first=(int)(m->live->cursor++%WORKERS64);
    for(int n=0;n<WORKERS64 && !m->stopped;n++){
        int i=(n+first)%WORKERS64;
        Worker *job=m->d.jobs+i;
        if(!ready(m,i) || (job->attached && code(m,job_pc(job)))) continue;
        WPark saved;
        w_activate(m,i,&saved);
        if(m->cpu.rip && !code(m,m->cpu.rip) && !m->yielded) w_step(m);
        if(m->cpu.trap){w_report(m);abort();}
        busy+=w_park(m,i,&saved) && !code(m,job_pc(job));
    }
    return busy;
}

/* Release exactly the runnable slots. WaitAll is the publication barrier,
   including for the main thread. Nothing here waits for a guest condition. */
u32 w_live_pass(Machine *m,u32 budget,int main_run)
{
    advance_clock(m);
    u32 busy=services(m);
    WLane *lanes[WORKERS64],*main_lane=NULL;
    HANDLE events[WORKERS64];
    DWORD count=0;
    for(int i=0;i<WORKERS64 && !m->stopped;i++){
        Worker *job=m->d.jobs+i;
        if(!ready(m,i) || !job->attached || !code(m,job_pc(job))) continue;
        WLane *lane=get_lane(m,i+1);
        if(!lane) goto failure;
        prepare(m,lane,i+1,budget);
        lanes[count]=lane;events[count++]=lane->done;
    }
    if(main_run && !m->main_suspend && !m->stopped){
        if(!count) return w_advance(m,budget);
        main_lane=get_lane(m,0);
        if(!main_lane) goto failure;
        prepare(m,main_lane,0,budget);
    }
    if(count) _InterlockedExchange(&m->live->running,1);
    for(DWORD j=0;j<count;j++) if(!SetEvent(lanes[j]->start)) abort();
    if(main_lane) execute(main_lane);
    if(count && WaitForMultipleObjects(count,events,TRUE,INFINITE)!=WAIT_OBJECT_0) abort();
    /* Exit/FLS and exception handlers can call back into the scheduler.
       Publish the whole cohort first. Reserve pending slots until delivery
       so a nested wait cannot reuse one of their lanes prematurely. */
    u32 used=main_lane?main_lane->used:0;
    if(main_lane){
        memcpy(&m->cpu,&main_lane->view.cpu,offsetof(X64Cpu,context));
        PUT(m->d.scratch+48,4,main_lane->fault.error);
        w_heap_publish(&main_lane->view);
    }
    for(DWORD j=0;j<count;j++){
        WLane *lane=lanes[j];
        Worker *job=m->d.jobs+lane->view.working-1;
        job->error=lane->fault.error;
        w_heap_publish(&lane->view);
        memcpy(job->regs,&lane->view.cpu,sizeof job->regs);
        if(lane->fault.code || !lane->view.cpu.rip || lane->view.cpu.trap)
            m->live->parked|=1ull<<(lane->view.working-1);
    }
    if(m->live->resets) m->live->publish(m);
    if(count) _InterlockedExchange(&m->live->running,0);
    for(DWORD j=0;j<count;j++){
        WLane *lane=lanes[j];
        int i=lane->view.working-1;
        if(m->live->parked&(1ull<<i)){
            m->live->parked&=~(1ull<<i);
            WPark saved;
            w_activate(m,i,&saved);
            if(lane->fault.code) deliver(m,lane->fault);
            if(m->cpu.trap){w_report(m);abort();}
            w_park(m,i,&saved);
        }
    }
    if(main_lane && main_lane->fault.code) deliver(m,main_lane->fault);
    if(main_run) return used;
    return count+busy;
failure:
    m->stopped=1;m->status=ERROR_NOT_ENOUGH_MEMORY;
    return 0;
}

/* A worker import can invoke guest code synchronously (e.g. InitOnce).
   Publish that callback's registers during a wait, preserving its native
   continuation. Only its caller may resume it. Other workers can signal
   it or inspect/edit its suspended register bank, including the main one. */
static void callback_wait(Machine *m)
{
    int i=m->working-1;
    Worker *job=m->d.jobs+i;
    WPark *outer=(WPark *)m->parked_main;
    u64 err=m->d.scratch+48,bit=1ull<<i;
    memcpy(job->regs,&m->cpu,sizeof job->regs);
    job->error=(u32)GET(err,4);
    m->cpu=outer->cpu;PUT(err,4,outer->error);
    m->working=m->yielded=0;m->parked_main=NULL;
    do{
        m->live->parked|=bit;
        w_poll_tasks(m);
        if(!w_live_pass(m,4096,0)) w_live_idle(m);
        m->live->parked&=~bit;
    }while(!m->stopped && job->wake!=BAD64 && !ready(m,i));
    outer->cpu=m->cpu;outer->error=GET(err,4);
    m->working=i+1;m->parked_main=&outer->cpu;
    memcpy(&m->cpu,job->regs,sizeof job->regs);
    PUT(err,4,job->error);
}

u32 w_live_run(Machine *m,u32 budget)
{
    if(m->working){
        u32 used=w_advance(m,budget);
        if(m->parked_main && (m->yielded==3 || m->yielded==1)) callback_wait(m);
        return used;
    }
    if(!budget || !code(m,m->cpu.rip)) return w_advance(m,budget);
    for(int i=0;i<WORKERS64;i++) if(m->d.jobs[i].handle){
        u32 used=w_live_pass(m,budget,1);
        if(m->main_suspend) w_schedule(m,budget);
        return used;
    }
    return w_advance(m,budget);
}
void w_live_idle(Machine *m)
{
    /* Only the owner polls guest timers and audio. All blocked OS workers
       stay in their indefinite kernel wait until their predicate succeeds. */
    m->live->idle(1);advance_clock(m);
}
void w_live_delay(Machine *m,u32 ms)
{
    advance_clock(m);
    u32 before=m->d.ms;
    do{
        if(!w_schedule(m,4096)){
            if(ms) w_live_idle(m);
            else m->live->idle(0);
        }
    }while(!m->stopped && m->d.ms-before<ms);
}
