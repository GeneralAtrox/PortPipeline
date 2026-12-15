#ifdef PORT_LUA_MODS
#include "sat.h"
#include "mod_dispatch.h"

static ModFrame stack[256];
static TcArgs copies[256];
static const ModEvent *hooks[64];
static u32 depth, count;

int mod_attach(const ModEvent *e)
{
    if (count == 64) return 0;
    hooks[count++] = e;
    return 1;
}
void mod_detach(void) { count = 0; }

const TcArgs *sat_lua_enter(u32 pc, const TcArgs *a)
{
    if (depth++ >= 256) return a;
    ModFrame *f = stack + depth-1;
    f->event = NULL;
    for (u32 i = 0; i < count; ++i) {
        if (hooks[i]->address != pc) continue;
        u32 args[8];
        memcpy(args, a->r, 16);
        memcpy(args+4, a->s, 16);
        mod_enter(f, hooks[i], args);
        TcArgs *out = copies + depth-1;
        *out = *a;
        memcpy(out->r, args, 16);
        memcpy(out->s, args+4, 16);
        return out;
    }
    return a;
}

u32 sat_lua_leave(u32 r)
{
    if (depth && --depth < 256) mod_leave(stack+depth, &r);
    return r;
}
#else
typedef int sat_without_lua;
#endif
