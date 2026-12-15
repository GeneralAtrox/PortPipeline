#pragma once
#include "port_addon.h"
#ifdef PORT_LUA_MODS
#include "lua_mods.h"
#include <string.h>
static int mod_requested;
static inline int mod_arg(const char *a, const char *v)
{
    if (strcmp(a, "--mod")) return 0;
    mod_requested = 1;
    return mod_option(v);
}
#define MOD_REGISTER() port_addon_register(&lua_mods)
#define MOD_REQUESTED() mod_requested
#else
#define MOD_REGISTER() 1
#define MOD_REQUESTED() 0
#define mod_arg(a, v) 0
#endif
