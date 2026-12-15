#ifdef PORT_LUA_MODS
#include <windows.h>
#include "mod_dispatch.h"

static SRWLOCK lock = SRWLOCK_INIT;
static const ModEvent *callbacks[64];
static u32 count;
static __declspec(thread) ModFrame stack[128];
static __declspec(thread) unsigned depth;

int mod_attach(const ModEvent *e)
{
    if (count == 64 || e->phase == MOD_AROUND) return 0;
    callbacks[count++] = e;
    return 1;
}
void mod_detach(void) { count = 0; }

void xb_lua_enter(u32 pc, const u64 *r)
{
    if (depth++ >= 128) return;
    ModFrame *f = stack + depth-1;
    f->event = NULL;
    AcquireSRWLockExclusive(&lock);
    for (u32 i = 0; i < count; ++i) {
        if (callbacks[i]->address != pc) continue;
        u32 args[8];
        for (u32 j = 0; j < 8; ++j) args[j] = (u32)r[j];
        mod_enter(f, callbacks[i], args);
        break;
    }
    ReleaseSRWLockExclusive(&lock);
}
void xb_lua_leave(u64 *r)
{
    if (!depth || --depth >= 128 || !stack[depth].event) return;
    u32 result = (u32)*r;
    AcquireSRWLockExclusive(&lock);
    mod_leave(stack+depth, &result);
    ReleaseSRWLockExclusive(&lock);
    if (result != (u32)*r) *r = result;
}
#endif
