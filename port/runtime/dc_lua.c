#ifdef PORT_LUA_MODS
#include "dc_hook.h"
#include "mod_dispatch.h"
enum { OWNER = 0x4c55414d };
static ModFrame stack[256];
static unsigned depth;
int dc_mod_sites(void);

static void enter(u32 pc, void *ctx)
{
    (void)pc;
    u32 args[8] = {0};
    if (depth++ < 256) mod_enter(stack+depth-1, ctx, args);
}

static void leave(u32 pc, void *ctx)
{
    (void)pc; (void)ctx;
    if (depth && --depth < 256) mod_leave(stack+depth, NULL);
}

int mod_attach(const ModEvent *e)
{
    /* DC observer sites have no register or result arguments. */
    if (e->phase == MOD_AROUND) return 0;
    for (u32 i = 0; i < e->count; ++i) {
        int bound = 0;
        for (const Binding *b = bindings; b->address; ++b)
            if (mod_map.events + b->event == e && b->slot == e->fields[i].slot && b->kind != B_INDEX) bound = 1;
        if (!bound || e->fields[i].source == MOD_RESULT) return 0;
    }
    return dc_mod_sites() && dc_hook_add(OWNER, e->address, enter, leave, NULL, (void *)e);
}
void mod_detach(void) { dc_hook_remove(OWNER); depth = 0; }
#else
typedef int dc_without_lua;
#endif
