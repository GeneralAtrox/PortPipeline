/* The only code that runs Lua. Each entry starts a fresh protected instruction budget.
 * No script object contains a host address, guest address, or a mutable mapping. */
#include <stdlib.h>
#include <float.h>
#include <string.h>
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "mod_vm.h"

#define LIMIT (4u * 1024u * 1024u)
typedef struct Snapshot {
    u8 *at, bytes[4];
    s64 value;
} Snapshot;
struct ModVM {
    lua_State *L;
    size_t used;
    u32 rng;
    int hooks[64], loading;
    Snapshot *snapshot;
};

static void *budget(void *ctx, void *ptr, size_t old, size_t size)
{
    ModVM *vm = ctx;
    if (!ptr) old = 0;
    if (size > LIMIT - (vm->used - old)) return NULL;
    void *next = NULL;
    if (size) next = realloc(ptr, size);
    else free(ptr);
    if (next || !size) vm->used = vm->used - old + size;
    return next;
}

static void quota(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    luaL_error(L, "instruction quota exceeded");
}

static int run(lua_State *L, int args)
{
    lua_sethook(L, quota, LUA_MASKCOUNT, 100000);
    int status = lua_pcall(L, args, 0, 0);
    lua_sethook(L, NULL, 0, 0);
    if (status == LUA_OK) return 1;
    const char *error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "script error";
    port_log("lua_mods: disabled: %.240s\n", error);
    lua_pop(L, 1);
    return 0;
}

static ModVM *state(lua_State *L) { return *(ModVM **)lua_getextraspace(L); }

static int random_number(lua_State *L)
{
    ModVM *vm = state(L);
    u32 x = vm->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    vm->rng = x;
    lua_pushnumber(L, x / 4294967296.0);
    return 1;
}

static int on(lua_State *L)
{
    ModVM *vm = state(L);
    size_t n;
    const char *key = luaL_checklstring(L, 1, &n);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    for (u32 i = 0; i < mod_map.event_count; i++) {
        const char *name = mod_map.events[i].name;
        if (strlen(name) != n || memcmp(key, name, n)) continue;
        if (!vm->loading || vm->hooks[i]) return luaL_error(L, "late or duplicate hook");
        lua_settop(L, 2);
        vm->hooks[i] = luaL_ref(L, LUA_REGISTRYINDEX);
        return 0;
    }
    return luaL_error(L, "unknown event");
}

static int scale_f32(lua_State *L)
{
    if (!lua_isinteger(L, 1) || !lua_isinteger(L, 2)) return luaL_error(L, "integer bits and percentage required");
    lua_Integer raw = lua_tointeger(L, 1), pct = lua_tointeger(L, 2);
    if (raw < 0 || raw > UINT32_MAX || pct < 0 || pct > 9999) return luaL_error(L, "invalid scale");
    u32 bits = (u32)raw;
    float x;
    memcpy(&x, &bits, 4);
    if ((bits & 0x7f800000u) == 0x7f800000u) return luaL_error(L, "nonfinite input");
    float origin = 0;
    if (lua_gettop(L) == 3) {
        lua_Integer old = lua_tointeger(L, 3);
        if (!lua_isinteger(L, 3) || old < 0 || old > UINT32_MAX ||
            (old & 0x7f800000u) == 0x7f800000u) return luaL_error(L, "invalid prior bits");
        u32 prior = (u32)old;
        memcpy(&origin, &prior, 4);
    }
    double scaled = origin + ((double)x - origin) * (double)pct / 100.0;
    if (scaled > FLT_MAX || scaled < -FLT_MAX) return luaL_error(L, "scale overflow");
    if (pct != 100) { x = (float)scaled; memcpy(&bits, &x, 4); }
    lua_pushinteger(L, bits);
    return 1;
}

static void sandbox(lua_State *L)
{
    /* Install an allow-list as _ENV. String methods also resolve through the string metatable.
     * No protected calls (a script cannot catch the quota), patterns, binary loading or finalizers. */
    lua_newtable(L);
    luaopen_base(L);
    static const char *const base[] = {"assert", "error", "ipairs", "select", "tonumber", "type", NULL};
    for (int i = 0; base[i]; ++i) {
        lua_getfield(L, -1, base[i]);
        lua_setfield(L, -3, base[i]);
    }
    lua_pop(L, 1);
    luaopen_math(L);
    lua_pushnil(L); lua_setfield(L, -2, "random");
    lua_pushnil(L); lua_setfield(L, -2, "randomseed");
    lua_setfield(L, -2, "math");
    luaopen_table(L);
    lua_pushnil(L); lua_setfield(L, -2, "move");
    lua_setfield(L, -2, "table");
    luaopen_string(L);
    static const char *const omit[] = {"dump", "find", "match", "gmatch", "gsub", "format", "pack",
                                       "packsize", "unpack", "rep", NULL};
    for (int i = 0; omit[i]; ++i) {
        lua_pushnil(L); lua_setfield(L, -2, omit[i]);
    }
    lua_setfield(L, -2, "string");
    lua_newtable(L);
    lua_pushcfunction(L, on); lua_setfield(L, -2, "on");
    lua_setfield(L, -2, "Hooks");
    lua_newtable(L);
    lua_pushcfunction(L, scale_f32); lua_setfield(L, -2, "scale_f32");
    lua_pushcfunction(L, random_number); lua_setfield(L, -2, "random");
    lua_setfield(L, -2, "Mod");
}

static s64 read_bytes(const u8 *bytes, u32 width, u32 sign)
{
    s64 value = 0;
    for (u32 i = 0; i < width; i++)
        value = value * 256 + bytes[mod_map.big_endian ? i : width - i - 1];
    s64 range = (s64)1 << (8 * width);
    return sign && value >= range / 2 ? value - range : value;
}

static void write_bytes(u8 *bytes, u32 width, s64 value)
{
    for (u32 i = 0; i < width; i++)
        bytes[mod_map.big_endian ? width - i - 1 : i] = (u8)((u64)value >> (8 * i));
}

static s64 clamped(lua_State *L, s64 lo, s64 hi)
{
    if (!lua_isinteger(L, -1)) return luaL_error(L, "expected an integer");
    s64 value = lua_tointeger(L, -1);
    return value < lo ? lo : value > hi ? hi : value;
}

static int initialize(lua_State *L)
{
    ModVM *vm = state(L);
    sandbox(L);
    lua_newtable(L);
    for (u32 i = 0; i < mod_map.patch_count; i++) {
        const ModPatch *p = mod_map.patches + i;
        if (lua_getfield(L, -1, p->group) == LUA_TNIL) {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setfield(L, -3, p->group);
        }
        if (p->count > 1) {
            if (!p->index) lua_newtable(L);
            else lua_getfield(L, -1, p->name);
            lua_pushinteger(L, p->retail);
            lua_seti(L, -2, p->index + 1);
        } else lua_pushinteger(L, p->retail);
        lua_setfield(L, -2, p->name);
        lua_pop(L, 1);
    }
    lua_setfield(L, -2, "Design");
    lua_pushvalue(L, 1);
    lua_pushvalue(L, -2);
    lua_setupvalue(L, -2, 1);
    vm->loading = 1;
    lua_call(L, 0, 0);
    vm->loading = 0;
    lua_getfield(L, -1, "Design");
    for (u32 i = 0; i < mod_map.patch_count; i++) {
        const ModPatch *p = mod_map.patches + i;
        lua_getfield(L, -1, p->group);
        lua_getfield(L, -1, p->name);
        if (p->count > 1) lua_geti(L, -1, p->index + 1);
        vm->snapshot[i].value = clamped(L, p->low, p->high);
        lua_pop(L, p->count > 1 ? 3 : 2);
    }
    return 0;
}

ModVM *mod_start(const char *script, size_t length)
{
    ModVM *vm = calloc(1, sizeof *vm + mod_map.patch_count * sizeof(Snapshot));
    if (!vm) return NULL;
    vm->snapshot = (Snapshot *)(vm + 1);
    vm->rng = 0x61726831u;
    for (u32 i = 0; i < mod_map.patch_count; i++) {
        const ModPatch *p = mod_map.patches + i;
        Snapshot *s = vm->snapshot + i;
        s->at = mod_ram(p->address, p->width);
        if (!s->at || read_bytes(s->at, p->width, p->sign) != p->retail) {
            port_log("lua_mods: unexpected retail bytes for %s.%s\n", p->group, p->name);
            free(vm);
            return NULL;
        }
        memcpy(s->bytes, s->at, p->width);
    }
    lua_State *L = vm->L = lua_newstate(budget, vm);
    if (L) {
        *(ModVM **)lua_getextraspace(L) = vm;
        lua_pushcfunction(L, initialize);
        if (luaL_loadbufferx(L, script, length, "@mod.lua", "t") != LUA_OK)
            port_log("lua_mods: load failed: %.240s\n", lua_tostring(L, -1));
        else if (run(L, 1)) return vm;
    }
    mod_close(vm);
    return NULL;
}

void mod_close(ModVM *vm)
{
    if (vm->L) lua_close(vm->L);
    free(vm);
}

void mod_apply(ModVM *vm)
{
    for (u32 i = 0; i < mod_map.patch_count; i++) {
        const ModPatch *p = mod_map.patches + i;
        Snapshot *s = vm->snapshot + i;
        write_bytes(s->at, p->width, s->value);
        port_log("lua_mods: %s.%s[%u] %lld -> %lld\n", p->group, p->name, p->index + 1, p->retail, s->value);
    }
}

void mod_restore(ModVM *vm)
{
    u32 total = 0, differences = 0;
    for (u32 i = 0; i < mod_map.patch_count; i++) {
        const ModPatch *p = mod_map.patches + i;
        Snapshot *s = vm->snapshot + i;
        memcpy(s->at, s->bytes, p->width);
        total += p->width;
        for (u32 j = 0; j < p->width; ++j) differences += s->at[j] != s->bytes[j];
    }
    port_log("lua_mods: restored %u bytes, %u differences\n", total, differences);
}

int mod_handles(ModVM *vm, const ModEvent *e) { return vm->hooks[e - mod_map.events]; }

static int dispatch(lua_State *L)
{
    const ModEvent *e = lua_touserdata(L, 1);
    s64 *values = lua_touserdata(L, 2);
    lua_newtable(L);
    for (u32 i = 0; i < e->count; i++) {
        lua_pushinteger(L, values[i]);
        lua_setfield(L, -2, e->fields[i].name);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, mod_handles(state(L), e));
    lua_pushvalue(L, -2);
    lua_call(L, 1, 0);
    for (u32 i = 0; i < e->count; i++) {
        const ModParam *p = e->fields + i;
        lua_getfield(L, -1, p->name);
        if (!p->writable && (!lua_isinteger(L, -1) || lua_tointeger(L, -1) != values[i]))
            return luaL_error(L, "read-only event field");
        values[i] = clamped(L, p->low, p->high);
        lua_pop(L, 1);
    }
    return 0;
}

/* Validate every source first. Commit only after all return fields have passed. */
int mod_call(ModVM *vm, const ModEvent *e, u32 args[8], u32 *result)
{
    s64 values[16], before[16];
    u8 *memory[16] = {0};
    lua_State *L = vm->L;
    for (u32 i = 0; i < e->count; ++i) {
        const ModParam *p = e->fields + i;
        u32 arg = args[p->slot];
        if (p->source == MOD_MEMORY) {
            if (!arg || arg > UINT32_MAX - p->offset) return 0;
            memory[i] = mod_ram(arg + p->offset, p->width);
            if (!memory[i]) return 0;
            values[i] = read_bytes(memory[i], p->width, p->sign);
        } else {
            if (p->source == MOD_RESULT && !result) return 0;
            u32 word = p->source == MOD_RESULT ? *result : arg;
            values[i] = p->sign ? (s64)(s32)word : (s64)word;
        }
        if (values[i] < p->low || values[i] > p->high) return 0;
        before[i] = values[i];
    }
    lua_pushcfunction(L, dispatch);
    lua_pushlightuserdata(L, (void *)e);
    lua_pushlightuserdata(L, values);
    if (!run(L, 2)) return 0;
    for (u32 i = 0; i < e->count; ++i) {
        const ModParam *p = e->fields + i;
        if (!p->writable || values[i] == before[i]) continue;
        if (memory[i]) write_bytes(memory[i], p->width, values[i]);
        else if (p->source == MOD_RESULT) *result = (u32)values[i];
        else args[p->slot] = (u32)values[i];
        port_log("lua_mods: %s.%s %lld -> %lld\n", e->name, p->name, before[i], values[i]);
    }
    return 1;
}
