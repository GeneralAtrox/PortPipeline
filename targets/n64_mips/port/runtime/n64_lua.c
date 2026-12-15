#ifdef PORT_LUA_MODS
#include "n64.h"
#include "mod_dispatch.h"

u64 n64_lua_mask;
static const ModEvent *events_by_pc[64];
static u32 count;
static ModFrame frame;

int mod_attach(const ModEvent *e)
{
    if (count == 64) return 0;
    events_by_pc[count++] = e;
    n64_lua_mask |= 1ull << ((e->address >> 2) & 63);
    return 1;
}
void mod_detach(void) { count = 0; n64_lua_mask = 0; }

int n64_lua_enter(Cpu *c, u32 pc)
{
    for (u32 i = 0; i < count; ++i) {
        if (events_by_pc[i]->address != pc) continue;
        u32 args[8];
        for (u32 j = 0; j < 8; ++j) args[j] = (u32)c->r[4+j];
        mod_enter(&frame, events_by_pc[i], args);
        for (u32 j = 0; j < 8; ++j)
            if ((u32)c->r[4+j] != args[j]) c->r[4+j] = (u64)(s64)(s32)args[j];
        return 1;
    }
    return 0;
}
void n64_lua_leave(Cpu *c)
{
    u32 result = (u32)c->r[2];
    mod_leave(&frame, &result);
    if (result != (u32)c->r[2]) c->r[2] = (u64)(s64)(s32)result;
}
#else
typedef int n64_without_lua;
#endif
