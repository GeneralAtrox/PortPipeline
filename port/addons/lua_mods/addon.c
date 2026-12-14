/* One VM on the guest thread. Keep the profile pinned until shutdown even if a hook fails. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "mod_vm.h"
#include "session.h"

#define MAX_SCRIPT (256u * 1024u)
static const char *selected;
static ModVM *active;
static char profile[9];

int mod_option(const char *path)
{
    if (!path || !*path || !strncmp(path, "--", 2)) return -1;
    selected = path;
    return port_addons_option("--addon", "lua_mods=on");
}

const char *mod_profile(void) { return *profile ? profile : NULL; }

static ModVM *load(char digest[9])
{
    char path[1024], mark[48];
    if (selected) {
        if (strlen(selected) >= sizeof path - 10) return NULL;
        strcpy_s(path, sizeof path, selected);
    } else {
        if (!port_module_file_name(NULL, path, sizeof path)) return NULL;
        char *slash = strrchr(path, '\\');
        if (!slash || (size_t)(slash - path) >= sizeof path - 16) return NULL;
        strcpy_s(slash, sizeof path - (size_t)(slash - path), "\\mods\\mod.lua");
    }
    unsigned long attributes = port_file_attributes(path);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        strcat_s(path, sizeof path, "\\mod.lua");
    FILE *file = port_fopen(path, "rb");
    if (!file) {
        port_log("lua_mods: cannot open %s\n", path);
        return NULL;
    }
    u8 *script = malloc(MAX_SCRIPT + 1);
    size_t size = script ? fread(script, 1, MAX_SCRIPT + 1, file) : 0;
    int ok = script && size <= MAX_SCRIPT && !ferror(file);
    fclose(file);
    ModVM *vm = NULL;
    u8 hash[32];
    if (ok && BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, script, (ULONG)size, hash, sizeof hash))) {
        snprintf(digest, 9, "%02x%02x%02x%02x", hash[0], hash[1], hash[2], hash[3]);
        snprintf(mark, sizeof mark, "*mod:lua_mods:%s", digest);
        if (session_replaying() && (!session_marked(mark) || session_marked("*mod:reloaded")))
            port_log("lua_mods: recording requires a matching, unchanged mod\n");
        else vm = mod_start((const char *)script, size);
    }
    free(script);
    return vm;
}

static int install(ModVM *vm)
{
    for (u32 i = 0; i < mod_map.event_count; ++i) {
        const ModEvent *e = mod_map.events + i;
        if (mod_handles(vm, e) && !mod_attach(e)) {
            mod_detach();
            return 0;
        }
    }
    mod_apply(vm);
    active = vm;
    return 1;
}

static int start(void)
{
    char digest[9], mark[48];
    ModVM *vm = load(digest);
    if (!vm) return 0;
    if (!install(vm)) {
        mod_close(vm);
        return 0;
    }
    memcpy(profile, digest, sizeof profile);
    snprintf(mark, sizeof mark, "*mod:lua_mods:%s", digest);
    session_mark(mark);
    port_log("lua_mods: %s\n", mark);
    return 1;
}

static void disable(void)
{
    if (!active) return;
    mod_detach();
    mod_restore(active);
    mod_close(active);
    active = NULL;
}

static void shutdown_mod(void)
{
    disable();
    profile[0] = 0;
}

int mod_reload(void)
{
    if (!*profile || session_replaying()) return 0;
    ModVM *old = active;
    if (old) mod_restore(old);
    char digest[9];
    ModVM *vm = load(digest);
    if (vm) {
        mod_detach();
        if (install(vm)) {
            if (old) mod_close(old);
            session_mark("*mod:reloaded");
            port_log("lua_mods: reloaded %s, session profile %s\n", digest, profile);
            return 1;
        }
        mod_close(vm);
        if (old && !install(old)) disable();
    } else if (old) mod_apply(old);
    port_log("lua_mods: reload refused\n");
    return 0;
}

static void reset_mod(void)
{
    if (active) mod_apply(active);
}

void mod_invoke(const ModEvent *event, u32 args[8], u32 *result)
{
    if (active && !mod_call(active, event, args, result)) {
        port_log("lua_mods: disabling %s\n", event->name);
        disable();
    }
}

const PortAddon lua_mods = {
    "lua_mods", "&Lua mods", "Apply a local design script in an isolated save profile", "Game", 0,
    PORT_ADDON_SAVE_ISOLATED | PORT_ADDON_MOD_VM, NULL, start, shutdown_mod, reset_mod
};
