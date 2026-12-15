/* Include after lua_mods.h and the generated map. No guest pointer enters Lua. */
#pragma once
enum { B_BASE, B_POINTER, B_INDEX, B_PREVIOUS };
typedef struct Binding {
    u32 event, slot, kind, address, argument, count, offset, width;
} Binding;
#include "mod_bindings.h"

static int bound_word(u32 addr, u32 width, u32 *value)
{
    const u8 *p = mod_ram(addr, width);
    if (!p) return 0;
    *value = 0;
    for (u32 i = 0; i < width; ++i)
        *value = (*value << 8) | p[mod_map.big_endian ? i : width - i - 1];
    return 1;
}

static int bind_fields(const ModEvent *event, const u32 *args, u32 *copy)
{
    for (const Binding *b = bindings; b->address; ++b) {
        if (mod_map.events + b->event != event) continue;
        u32 value = b->address;
        if (b->kind == B_INDEX) {
            u32 word;
            for (value = 0; value < b->count; ++value) {
                if (!bound_word(b->address + value * 4, 4, &word)) return 0;
                if (word && word == args[b->argument]) break;
            }
            if (value == b->count) return 0;
        } else if (b->kind != B_BASE) {
            if (b->kind != B_PREVIOUS || !b->argument) {
                if (!bound_word(value, 4, &value) || !mod_ram(value, 1)) return 0;
            }
            if (b->kind == B_PREVIOUS && (value > UINT32_MAX - b->offset ||
                !bound_word(value + b->offset, b->width, &value))) return 0;
        }
        if (b->kind == B_PREVIOUS && b->width < 4) {
            for (u32 i = 0; i < event->count; ++i) {
                const ModParam *p = event->fields + i;
                if (p->slot == b->slot && p->sign && (value & (1u << (8*b->width-1))))
                    value |= UINT32_MAX << (8*b->width);
            }
        }
        copy[b->slot] = value;
    }
    return 1;
}
