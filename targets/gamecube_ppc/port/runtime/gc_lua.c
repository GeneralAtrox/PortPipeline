/* GameCube ABI adapter. CPU registers and pointers never enter the Lua environment. */
#include "gc.h"
#include "gc_hook.h"
#include "lua_mods.h"
#include "mod_design.h"

enum { OWNER = 0x4c55414d };

u8 *mod_ram(u32 address, u32 length)
{
    if (address - 0x80000000u >= GC_MEM1_SIZE) return NULL;
    /* A mod keeps its patches' pointers and writes through them later, unseen: its pages always count as changed */
    u8 *p = gc_ram(address, length);
    if (p) gc_pages_pin((u32)(p - gc_mem1), length);
    return p;
}

#include "mod_bind.h"

static void pre(u32 addr, const TcArgs *a, void *ctx)
{
    (void)addr;
    TcArgs copy = *a;
    if (bind_fields(ctx, a->r, copy.r)) mod_invoke(ctx, copy.r, NULL);
}

static void post(u32 addr, const TcArgs *a, GcRet *o, GcOrigFn orig, void *ctx)
{
    (void)addr;
    TcArgs copy = *a;
    int valid = bind_fields(ctx, a->r, copy.r);
    orig(a, o);
    if (valid) mod_invoke(ctx, copy.r, o->kind == 1 || o->kind == 4 ? &o->r3 : NULL);
}

static void around(u32 addr, const TcArgs *a, GcRet *o, GcOrigFn orig, void *ctx)
{
    (void)addr;
    TcArgs copy = *a;
    mod_invoke(ctx, copy.r, NULL);
    orig(&copy, o);
}

int mod_attach(const ModEvent *event)
{
    return gc_hook_add(OWNER, event->address, event->phase == MOD_PRE ? pre : NULL,
                       NULL, event->phase == MOD_POST ? post : event->phase == MOD_AROUND ? around : NULL,
                       (void *)event);
}

void mod_detach(void) { gc_hook_remove(OWNER); }
