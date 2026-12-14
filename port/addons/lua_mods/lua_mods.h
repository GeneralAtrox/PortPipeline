#ifndef PORT_LUA_MODS_H
#define PORT_LUA_MODS_H
#include "port_addon.h"

typedef struct ModPatch {
    const char *group, *name;
    u32 address, index, count, width, sign;
    s64 low, high, retail;
} ModPatch;

enum { MOD_ARGUMENT, MOD_MEMORY, MOD_RESULT };
enum { MOD_PRE, MOD_POST, MOD_AROUND };
typedef struct ModParam {
    const char *name;
    u32 source, slot, offset, width, sign, writable;
    s64 low, high;
} ModParam;
typedef struct ModEvent {
    const char *name;
    u32 address, phase;
    const ModParam *fields;
    u32 count;
} ModEvent;
typedef struct ModMap {
    const ModPatch *patches;
    u32 patch_count;
    const ModEvent *events;
    u32 event_count, big_endian;
} ModMap;

/* Link one trusted map (generated from the user's binary) and a console adapter.
 * Only the adapter sees the console ABI. map_ram must reject non-RAM and partial spans. */
extern const ModMap mod_map;
u8 *mod_ram(u32 address, u32 length);
int mod_attach(const ModEvent *event);
void mod_detach(void);
void mod_invoke(const ModEvent *event, u32 args[8], u32 *result);

extern const PortAddon lua_mods;
int mod_option(const char *path);
int mod_reload(void);
const char *mod_profile(void);
#endif
