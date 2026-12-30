#include "w32_history.h"
#include "w32_loader.h"

typedef struct { u32 id,due,period,proc,user,generation; } Timer;
static Timer timers[32];
static u32 serial;
static int delivering;

int w_timer_ready(void)
{
    if (delivering) return 1;
    for (u32 i=0;i<32;++i)
        if (timers[i].id && timers[i].due<=w_ms) return 1;
    return 0;
}

void w_timer_run(void)
{
    delivering=1;
    for (u32 i=0;i<32;++i) {
        Timer *t=timers+i;
        if (!t->id || t->due>w_ms) continue;
        u32 args[]={t->id,0,t->user,0,0};
        if (t->period) t->due+=((w_ms-t->due)/t->period+1)*t->period;
        else t->id=0;
        w_guard(t->proc,t->generation);
        w_callback(t->proc,args,5,0);
    }
    delivering=0;
}

u32 w_winmm(WApi api,const u32 *a)
{
    switch (api) {
    case A_timeGetTime: return w_ms;
    case A_timeGetDevCaps:
        if (a[1]<8) return 97;
        wr32(a[0],1); wr32(a[0]+4,65535); return 0;
    case A_timeBeginPeriod: case A_timeEndPeriod: return a[0] && a[0]<=65535 ? 0 : 97;
    case A_timeSetEvent:
        if (!a[0] || a[0]>65535 || !a[2] || (a[4]&0x30)) return 0;
        for (u32 i=0;i<32;++i) if (!timers[i].id) {
            Timer t={++serial,w_ms+a[0],a[4]&1 ? a[0] : 0,a[2],a[3],w_instance(a[2])};
            timers[i]=t; return serial;
        }
        return 0;
    case A_timeKillEvent:
        for (u32 i=0;i<32;++i) if (a[0] && timers[i].id==a[0]) { timers[i].id=0; return 0; }
        return 97;
    default: w_fail("timer API",api);
    }
}

void w_state_timer(Snapshot *s)
{
    SAVE(timers);
    SAVE(serial);
    SAVE(delivering);
}
