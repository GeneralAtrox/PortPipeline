/* The busiest imports, bound once by name. Each does exactly what the named
   route does; the long name chains stay for everything else. */
#include "w64.h"
#include "pacing.h"
#include <windows.h>

#define HOT(f) static u64 f(Machine *m,const char *name)
HOT(enter)
{
    u64 a=m->cpu.rcx;
    return w_take(m,a,1,0)?1:w_threads(m,name);
}
HOT(leave){(void)name;w_leave(m,m->cpu.rcx,1,0);return 0;}
HOT(acquire){return w_take(m,m->cpu.rcx,0,0)?1:w_threads(m,name);}
HOT(acquire_shared){return w_take(m,m->cpu.rcx,0,1)?1:w_threads(m,name);}
HOT(release){(void)name;w_leave(m,m->cpu.rcx,0,0);return 0;}
HOT(release_shared){(void)name;w_leave(m,m->cpu.rcx,0,1);return 0;}
HOT(tls_get){(void)name;return w_local_value(m,0,0,1);}
HOT(tls_set){(void)name;return w_local_value(m,0,1,0);}
HOT(fls_get){(void)name;return w_local_value(m,1,0,1);}
HOT(fls_set){(void)name;return w_local_value(m,1,1,0);}
HOT(last_error){(void)name;return (u32)GET(m->d.scratch+48,4);}
HOT(set_error){(void)name;PUT(m->d.scratch+48,4,(u32)m->cpu.rcx);return 0;}
HOT(heap_alloc){(void)name;return w_heap_alloc(m,m->cpu.r8);}
HOT(heap_free){(void)name;w_free(m,m->cpu.r8);return 1;}
HOT(counter){(void)name;PUT(m->cpu.rcx,8,w_tick_us(&m->d));return 1;}

Service w_hot(const WImport *s)
{
    static const struct { const char *name;Service service; } table[]={
        {"EnterCriticalSection",enter},{"LeaveCriticalSection",leave},
        {"AcquireSRWLockExclusive",acquire},{"AcquireSRWLockShared",acquire_shared},
        {"ReleaseSRWLockExclusive",release},{"ReleaseSRWLockShared",release_shared},
        {"GetLastError",last_error},{"SetLastError",set_error},{"HeapFree",heap_free},{"HeapAlloc",heap_alloc},
        {"QueryPerformanceCounter",counter},
        {"TlsGetValue",tls_get},{"TlsSetValue",tls_set},{"FlsGetValue",fls_get},{"FlsSetValue",fls_set},
        {"SleepConditionVariableSRW",w_threads},{"SleepConditionVariableCS",w_threads},
        {"WakeConditionVariable",w_threads},{"WakeAllConditionVariable",w_threads}
    };
    for(u32 k=0;k<sizeof table/sizeof *table;k++)
        if(!strcmp(s->name,table[k].name)) return table[k].service;
    return s->service;
}
