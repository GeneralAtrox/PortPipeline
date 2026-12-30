#include <windows.h>
#include "w32_loader.h"
#include "w32_threads.h"
#include "w32_history.h"
u64 w_fiber_epoch; /* topology only, never the number of times a worker ran */
u32 w_worker_mask;

void w_yield(void)
{
    if (w_loader_lock) return;
    WThread *current=w_thread;
    for (u32 i=0;i<17;++i) {
        WThread *next=threads+(current->tid+i)%17;
        if (next==threads+16 && !w_timer_ready()) continue;
        if (next->fiber && !next->done && !next->suspended && next!=current) {
            w_thread=next;
            if (current==threads) SwitchToFiber(next->fiber);
            else {
                w_worker_mask|=1u<<(current->tid-1);
                w_worker_switch(next->fiber);
            }
            return;
        }
    }
    if (current->done || current==threads+16) w_finish(0);
}
