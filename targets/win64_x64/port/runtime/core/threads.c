/* Both schedulers use the same register banks. Keep the host dispatch
   pointers out of saved registers and guest thread handles. */
#include "w64.h"
#include "tasks.h"
#include "pacing.h"

u64 w_spawn(Machine *m,u64 fn,u64 arg)
{
    for(int i=0;i<WORKERS64;i++){
        Worker *job=m->d.jobs+i;
        if(job->handle) continue;
        u64 stack=w_alloc(m,0x120000),h=w_alloc(m,24);
        if(!stack || !h){w_free(m,stack);w_free(m,h);return 0;}
        u64 teb=(stack+0x100fff)&~4095ull;
        PUT(teb+8,8,teb);PUT(teb+16,8,stack);PUT(teb+0x30,8,teb);
        PUT(teb+0x60,8,GET(STACK64+0x60,8));
        if(!w_tls(m,teb)){w_free(m,stack);w_free(m,h);return 0;}
        w_stack_init(m,teb,(stack+4095)&~4095ull);
        PUT(teb+0x48,8,(u32)i+2);
        X64Cpu c;
        x64_init(&c);
        c.rsp=teb-40;c.gs_base=teb;c.rcx=arg;c.rip=fn;
        PUT(c.rsp,8,0);PUT(h+4,4,1);PUT(h+16,8,stack);
        memcpy(job->regs,&c,sizeof job->regs);
        memset(job,0,offsetof(Worker,regs));job->teb=teb;
        job->wake=job->condition=0;job->handle=h;
        return h;
    }
    return 0;
}

/* Queued references, including overflow beyond WORKERS64, are in guest
   memory. A callback can wait for its submitter, so never run it inline. */
static int start_work(Machine *m,u64 work,u64 fn,u64 arg)
{
    u64 h=w_spawn(m,fn,arg);
    if(!h) return 0;
    for(int i=0;i<WORKERS64;i++) if(m->d.jobs[i].handle==h){
        Worker *job=m->d.jobs+i;
        job->work=work;
        if(work!=BAD64){
            memcpy(job->regs+offsetof(X64Cpu,rcx),&h,8);
            memcpy(job->regs+offsetof(X64Cpu,rdx),&arg,8);
            memcpy(job->regs+offsetof(X64Cpu,r8),&work,8);
        }
        break;
    }
    return 1;
}
int w_submit(Machine *m,u64 work,u64 fn,u64 arg)
{
    Tasks *t=tasks(m,0);
    if((t && t->first) || !start_work(m,work,fn,arg)){
        if(!t) t=tasks(m,1);
        if(!t) return 0;
        u64 node=w_alloc(m,32);
        if(!node) return 0;
        PUT(node+8,8,work);PUT(node+16,8,fn);PUT(node+24,8,arg);
        if(t->last) PUT(t->last,8,node);
        else t->first=node;
        t->last=node;
    }
    if(work!=BAD64) PUT(work+16,8,GET(work+16,8)+1);
    return 1;
}
void w_pending(Machine *m,u64 cancel)
{
    Tasks *t=tasks(m,0);
    if(!t) return;
    u64 prev=0;
    for(u64 p=t->first;p;){
        u64 next=GET(p,8),work=GET(p+8,8);
        if(cancel && work!=cancel){prev=p;p=next;continue;}
        if(cancel) PUT(work+16,8,GET(work+16,8)-1);
        else if(!start_work(m,work,GET(p+16,8),GET(p+24,8))) break;
        if(prev) PUT(prev,8,next);
        else t->first=next;
        if(!next) t->last=prev;
        w_free(m,p);p=next;
    }
}

u32 w_run(Machine *m,u32 budget,int *spun)
{
    u64 at=m->cpu.rip;
    u32 used=m->live && !m->working?w_live_run(m,budget):w_advance(m,budget);
    *spun=m->dx12_service && used==1 && m->cpu.rip==at && at-m->base<m->p->length;
    return used;
}

/* Only the service owner borrows the register bank between compute grants. */
void w_activate(Machine *m,int i,WPark *saved)
{
    Worker *job=m->d.jobs+i;
    saved->cpu=m->cpu;
    m->parked_main=&saved->cpu;
    memcpy(&m->cpu,job->regs,sizeof job->regs);
    m->working=i+1;m->yielded=0;
    u64 err=m->d.scratch+48;saved->error=GET(err,4);
    PUT(err,4,job->error);
    if(!job->attached){job->attached=1;w_notify(m,2);}
}

u32 w_park(Machine *m,int i,const WPark *saved)
{
    Worker *job=m->d.jobs+i;
    u64 err=m->d.scratch+48;
    u32 busy=0;
    if(!m->cpu.rip || m->yielded==2){
        u64 h=job->handle;
        PUT(h,4,1);PUT(h+8,8,m->cpu.rax);
        w_detach(m);w_notify(m,3);
        w_free(m,job->description);
        for(u32 j=0;j<m->p->nmod;j++)
            w_free(m,GET(m->cpu.gs_base+4096+8ull*j,8));
        w_stack_release(m,job->teb);
        w_free(m,GET(h+16,8));
        memset(m->d.waits+i+1,0,sizeof(Waiter));
        job->handle=0;
        if(job->work==BAD64){job->work=0;w_free(m,h);}
        else if(job->work){
            u64 work=job->work;
            job->work=0;
            w_free(m,h);
            PUT(work+16,8,GET(work+16,8)-1);
            if(!GET(work+16,8)) w_free(m,work);
        }
        Tasks *t=tasks(m,0);
        for(int j=0;t && j<64;j++){
            Pool *p=t->pool+j;
            if(p->worker!=h) continue;
            p->worker=0;
            if(p->closing) memset(p,0,sizeof *p);
            w_free(m,h);
            break;
        }
    }else{
        busy+=!m->yielded || m->yielded==4; /* 4: it only let a lock's waiter go first. */
        memcpy(job->regs,&m->cpu,sizeof job->regs);
    }
    job->error=(u32)GET(err,4);PUT(err,4,saved->error);
    m->parked_main=NULL;
    m->cpu=saved->cpu;m->working=m->yielded=0;
    return busy;
}

/* Returns how many workers still had work when their budget ran out. */
static u32 schedule_pass(Machine *m,u32 budget)
{
    u32 busy=0;
    if(m->working) return 0;
    w_poll_tasks(m);
    if(m->audio_service && m->d.endpoint) m->audio_service(m,"@clock");
    if(m->live) return w_live_pass(m,budget,0);
    for(int i=0;i<WORKERS64;i++){
        Worker *job=m->d.jobs+i;
        if(!job->handle || job->suspended || job->wake>m->d.ms) continue;
        const Waiter *w=m->d.waits+i+1;
        if(w->key && !w->signaled && !w->timed && m->d.ms<w->until) continue;
        WPark saved;
        w_activate(m,i,&saved);
        for(u32 k=0;k<budget && m->cpu.rip && !m->yielded && !m->stopped;){
            int spun;
            k+=w_run(m,budget-k,&spun);
            if(spun && !m->yielded) m->yielded=1; /* Waiting, not working. */
            if(m->cpu.trap){
                fprintf(stderr,"Win64 trap %u on thread %d at guest %llx\n",m->cpu.trap-1,m->working,m->cpu.rip);
                w_report(m);abort();
            }
        }
        busy+=w_park(m,i,&saved);
    }
    return busy;
}

/* A collector on a worker can span multiple grants. Never return into
   the suspended main thread while it is walking the parked register bank. */
u32 w_schedule(Machine *m,u32 budget)
{
    if(m->working || !budget) return 0;
    u32 busy=schedule_pass(m,budget);
    u32 idle=0;
    while(!m->stopped && m->main_suspend){
        if(!busy){
            if(++idle==60000){m->stopped=1;m->status=1460;break;}
            w_stalled(m);
            if(m->live) w_live_idle(m);else m->d.ms++;
        }else idle=0;
        busy=schedule_pass(m,budget);
    }
    return busy;
}

/* Longer than any guest sleep, and part of the saved worker. */
#define SHOWN BAD64
void w_shown(Machine *m)
{
    if(m->working){m->d.jobs[m->working-1].wake=SHOWN;m->yielded=1;}
}
void w_next_frame(Machine *m)
{
    for(int i=0;i<WORKERS64;i++) if(m->d.jobs[i].wake==SHOWN) m->d.jobs[i].wake=0;
}
void w_catch_up(Machine *m)
{
    for(int j=0;j<32 && !m->posted && !m->stopped && w_schedule(m,4096);j++);
}

void w_share(Machine *m)
{
    /* Equal shares: on real processors a loader runs as fast as the main thread. */
    u32 busy=w_schedule(m,m->dx12_service?1024:128);
    if(!m->live && m->dx12_service && !busy && !m->posted && m->d.slices>=1u<<20 && m->d.slices%16384==0) m->d.ms++;
}

/* The main thread is blocked. Its clock only runs once every worker is idle,
   or a long job would look like a slow frame and earn catch-up updates. */
void w_block(Machine *m)
{
    w_stalled(m);w_next_frame(m);
    if(!w_schedule(m,m->live?65536:4096) && (m->live || !m->posted)){
        if(m->live) w_live_idle(m);else m->d.ms++;
    }
}

void w_delay(Machine *m,u32 ms)
{
    if(m->working){
        m->d.jobs[m->working-1].wake=(u64)m->d.ms+ms;
        m->yielded=1;
    }else{
        w_stalled(m);w_next_frame(m);
        if(m->live){w_live_delay(m,ms);return;}
        m->d.ms+=ms;
        w_schedule(m,ms?4096:128);
    }
}

int w_alert(Machine *m)
{
    Tasks *t=tasks(m,0);
    if(!t) return 0;
    for(int j=0;j<32;j++) if(m->d.timers[j]) w_tick_timer(m,m->d.timers[j]);
    u64 h=m->working?m->d.jobs[m->working-1].handle:BAD64-1;
    int ran=0;
    for(u32 i=0;t && i<t->count && !m->stopped;){
        Apc a=t->apc[i];
        if(a.target!=h){i++;continue;}
        t->count--;
        memmove(t->apc+i,t->apc+i+1,sizeof a*(t->count-i));
        w_call(m,a.fn,a.arg,(u32)a.time,a.time>>32,0);ran=1;
    }
    return ran;
}
/* Serialize callbacks on each object. Distinct registrations may run
   concurrently on the cooperative workers. Waits disarm on either result. */
static void poll_pool(Machine *m,Tasks *t)
{
    for(int j=0;j<64;j++){
        Pool *p=t->pool+j;
        if(!p->handle || p->closing || p->worker) continue;
        int ready=p->event && w_ready(m,p->event,0);
        if(!ready && p->due>m->d.ms) continue;
        u64 h=w_spawn(m,p->fn,p->handle);
        if(!h) return;
        if(ready) w_ready(m,p->event,1);
        p->worker=h;
        for(int k=0;k<WORKERS64;k++) if(m->d.jobs[k].handle==h){
            u8 *regs=m->d.jobs[k].regs;
            u64 status=p->wait && !ready?258:0;
            memcpy(regs+offsetof(X64Cpu,rdx),&p->arg,8);
            memcpy(regs+offsetof(X64Cpu,r8),&p->handle,8);
            memcpy(regs+offsetof(X64Cpu,r9),&status,8);
        }
        p->event=0;
        p->due=p->period?(u64)m->d.ms+p->period-(m->d.ms-p->due)%p->period:BAD64;
    }
}

void w_poll_tasks(Machine *m)
{
#ifdef W64_MF
    w_mf_tick(m);
#endif
#ifdef W64_JOYSTICKS
    w_pad_tick(m);
#endif
#ifdef W64_ADDRESS_EX
    w_finish_dns(m);
#endif
    Tasks *t=tasks(m,0);
    if(t && t->first) w_pending(m,0);
    if(t) poll_pool(m,t);
    for(int j=0;t && j<64;j++){
        Callback *c=t->calls+j;
        if(!c->fn || (c->once && c->due==BAD64 && !c->event)) continue;
        int signaled=c->event && w_ready(m,c->event,0);
        if(!signaled && c->due>m->d.ms) continue;
        u64 h=w_spawn(m,c->fn,c->arg);
        if(!h) return;
        if(signaled) w_ready(m,c->event,1);
        for(int k=0;k<WORKERS64;k++) if(m->d.jobs[k].handle==h){
            u64 value=!signaled;
            memcpy(m->d.jobs[k].regs+offsetof(X64Cpu,rdx),&value,8);
        }
        if(c->once){c->due=BAD64;if(c->event) c->fn=0;}
        else c->due=c->period==UINT32_MAX?BAD64:(u64)m->d.ms+c->period;
    }
}
