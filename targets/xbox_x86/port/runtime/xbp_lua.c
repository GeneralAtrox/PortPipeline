#ifdef PORT_LUA_MODS
#include "xbp_hook.h"
#include "mod_dispatch.h"
enum { OWNER = 0x4c55414d };

static void invoke(XbCpu *c, u32 pc, XbpOrigFn retail, void *ctx)
{
    (void)pc;
    ModFrame f;
    u32 a[8] = {c->ecx, c->edx, c->eax, c->ebx, c->esi, c->edi, c->ebp, c->esp};
    mod_enter(&f, ctx, a);
    c->ecx = a[0];
    c->edx = a[1];
    retail(c);
    mod_leave(&f, &c->eax);
}

int mod_attach(const ModEvent *e)
{
    for (u32 i = 0; i < e->count; ++i) {
        const ModParam *p = e->fields+i;
        if (p->writable && p->source == MOD_ARGUMENT && p->slot > 1) return 0;
    }
    return xbp_hook_add(OWNER, e->address, NULL, NULL, invoke, (void *)e);
}
void mod_detach(void) { xbp_hook_remove(OWNER); }
#endif
