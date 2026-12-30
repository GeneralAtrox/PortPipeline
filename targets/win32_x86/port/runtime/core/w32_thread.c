#include <windows.h>
#include "w32_loader.h"
#include "w32_threads.h"
#include "w32_history.h"

WThread threads[17];
WThread *w_thread=threads;

static void WINAPI timer_worker(void *unused)
{
    (void)unused;
    for (;;) {
        w_timer_run();
        w_yield();
    }
}

static void WINAPI primary(void *unused)
{
    (void)unused;
    if (w_install_key) w_install(w_install_key);
    w_loader_start();
    u32 result=w_callback(w_entry,NULL,0,0);
    w_notify(0);
    w_finish(result);
}

void w_dispose_threads(void)
{
    for (u32 i=0;i<17;++i) if (threads[i].fiber) {
        DeleteFiber(threads[i].fiber);
        threads[i].fiber=NULL;
    }
}

void w_threads(void)
{
    w_worker_mask=0;
    w_teb(threads,1,4u<<20);
    w_teb(threads+16,17,1u<<20);
    threads[16].fiber=CreateFiberEx(0,8u<<20,FIBER_FLAG_FLOAT_SWITCH,timer_worker,NULL);
    if (!threads[16].fiber) w_fail("timer fiber",0);
    threads->fiber=CreateFiberEx(0,32u<<20,FIBER_FLAG_FLOAT_SWITCH,primary,NULL);
    if (!threads->fiber) w_fail("fiber initialization",0);
}

void w_retire(void)
{
    w_fls_exit();
    w_notify(3);
    if (rd32(w_thread->teb+16)) w_sync(A_ConvertFiberToThread,NULL);
    w_thread->done=1;
    for (u32 i=0;i<512;++i) if (handles[i].type==W_MUTEX && handles[i].owner==w_thread->tid) {
        handles[i].owner=0; handles[i].count=0; handles[i].manual=1;
    }
    w_yield();
    w_fail("retired thread resumed",0);
}

static void WINAPI start(void *context)
{
    WThread *t=context;
    w_notify(2);
    w_guard(t->start,t->start_generation);
    t->exit_code=w_callback(t->start,&t->param,1,1);
    w_retire();
}

u32 w_start(const u32 *a)
{
    if ((a[4]&~4u) || a[1]>16u<<20) return w_error(87);
    for (u32 i=1;i<16;++i) if (!threads[i].fiber) {
        WThread *t=threads+i;
        w_teb(t,i+1,a[1]>1048576 ? a[1] : 1048576);
        t->suspended=!!(a[4]&4);
        t->start=a[2]; t->start_generation=w_instance(a[2]); t->param=a[3];
        t->fiber=CreateFiberEx(0,8u<<20,FIBER_FLAG_FLOAT_SWITCH,start,t);
        if (!t->fiber) return w_error(8);
        ++w_fiber_epoch; /* old checkpoints do not own this new stack */
        if (a[5]) wr32(a[5],t->tid);
        return w_new(W_THREAD,t);
    }
    return w_error(8);
}
