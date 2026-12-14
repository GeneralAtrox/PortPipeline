/* GameCube ABI adapter. CPU registers and pointers never enter the Lua environment. */
#include "gc.h"
#include "gc_hook.h"
#include "lua_mods.h"
#include "gc_design.h"

enum { OWNER = 0x4c55414d };

u8 *mod_ram(u32 address, u32 length)
{
    if (address - 0x80000000u >= GC_MEM1_SIZE) return NULL;
    return gc_ram(address, length);
}

/* Bindings decorate a copy of the arguments. Only reviewed fields reach the VM.
 * For a post hook, snapshot entry values on this invocation's stack before calling retail. */
enum { B_BASE, B_POINTER, B_INDEX, B_PREVIOUS };
typedef struct Binding {
    u32 event, slot, kind, address, argument, count, offset;
} Binding;
#include "gc_bindings.h"

static int bind_fields(const ModEvent *event, const TcArgs *a, TcArgs *copy)
{
    for (const Binding *b = bindings; b->address; ++b) {
        if (mod_map.events + b->event != event) continue;
        u32 value = b->address;
        if (b->kind == B_INDEX) {
            for (value = 0; value < b->count; ++value)
                if (a->r[b->argument] && rd32(b->address + value * 4) == a->r[b->argument]) break;
            if (value == b->count) return 0;
        } else if (b->kind != B_BASE) {
            value = rd32(b->address);
            if (!mod_ram(value, 1)) return 0;
            if (b->kind == B_PREVIOUS) {
                if (!mod_ram(value + b->offset, 2)) return 0;
                value = rd16(value + b->offset);
            }
        }
        copy->r[b->slot] = value;
    }
    return 1;
}

static void pre(u32 addr, const TcArgs *a, void *ctx)
{
    (void)addr;
    TcArgs copy = *a;
    if (bind_fields(ctx, a, &copy)) mod_invoke(ctx, copy.r, NULL);
}

static void post(u32 addr, const TcArgs *a, GcRet *o, GcOrigFn orig, void *ctx)
{
    (void)addr;
    TcArgs copy = *a;
    int valid = bind_fields(ctx, a, &copy);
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
