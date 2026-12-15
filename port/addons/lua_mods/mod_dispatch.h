/* Synchronous guest calls. Maintain entry snapshots across recursion and
 * leave the VM lock free while retail executes, even on the threaded kit. */
#pragma once
#include "lua_mods.h"
#include "mod_design.h"
#include "mod_bind.h"
#include <string.h>

u8 *mod_ram(u32 address, u32 length)
{
    if (!length || address > UINT32_MAX - (length-1)) return NULL;
    const u8 *p = console_guest_ptr(address, 1);
    return p && console_guest_ptr(address+length-1, 1) == p+length-1 ? (u8 *)p : NULL;
}

typedef struct ModFrame {
    const ModEvent *event;
    u32 args[8];
} ModFrame;

static void mod_enter(ModFrame *f, const ModEvent *event, u32 *args)
{
    f->event = NULL;
    if (!event) return;
    memcpy(f->args, args, sizeof f->args);
    if (!bind_fields(event, args, f->args)) return;
    if (event->phase == MOD_POST) f->event = event;
    else {
        mod_invoke(event, f->args, NULL);
        if (event->phase == MOD_AROUND) memcpy(args, f->args, sizeof f->args);
    }
}

static void mod_leave(ModFrame *f, u32 *result)
{
    if (f->event) mod_invoke(f->event, f->args, result);
}
