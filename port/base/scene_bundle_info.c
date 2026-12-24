/* What every bundle holds beside its own capture (scene_bundle.h): the build and the PC it ran on, the player's
 * settings, Phangrade's context, the log and the co-op partners' logs. Only files named here are read: no folder of a game,
 * its saves or its disc is ever searched.
 * Nearest existing: scene_dump_doc.c's "build" and "host" - a few lines each for the prompt, no PC, no settings, no logs. */
#include <intrin.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "scene_bundle.h"
#include "console.h"
#include "host.h"
#include "scene_host.h"
#include "scene_json.h"

#define PEER_LOGS 8u
#define PEER_BYTES (512u << 10)

const char *gfx_adapter_name(void); /* present_device.c */

static void cpu_name(char out[49])
{
    int r[4];
    memset(out, 0, 49);
    __cpuid(r, (int)0x80000000);
    if ((u32)r[0] < 0x80000004u) return;
    for (int i = 0; i < 3; i++) {
        __cpuid(r, (int)0x80000002 + i);
        memcpy(out + 16 * i, r, 16);
    }
}

static void windows_version(Json *j)
{
    typedef LONG(WINAPI * Fn)(OSVERSIONINFOW *);
    OSVERSIONINFOW v = {sizeof v};
    HMODULE m = GetModuleHandleW(L"ntdll.dll");
    Fn fn = m ? (Fn)(void *)GetProcAddress(m, "RtlGetVersion") : NULL; /* GetVersionEx answers for the manifest, not the PC */
    if (fn && !fn(&v)) json_f(j, "\"Windows %lu.%lu.%lu\"", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    else json_put(j, "\"Windows\"");
}

static char *build_json(size_t *n, int live)
{
    Json j = {0};
    char cpu[49], exe[520];
    SYSTEM_INFO si;
    MEMORYSTATUSEX mem = {sizeof mem};
    PortView v = {0};
    int argc = 0;
    char *const *argv = host_args(&argc);
    cpu_name(cpu);
    GetSystemInfo(&si);
    GlobalMemoryStatusEx(&mem);
    scene_exe_path(exe, sizeof exe);
    if (live) console_view(&v);
    json_put(&j, "{\n  \"format\": \"port_build_v1\",\n  \"console\": ");
    json_str(&j, port_console.id, 32);
    json_put(&j, ",\n  \"game\": ");
    json_str(&j, port_console.game, 128);
    json_put(&j, ",\n  \"version\": ");
    json_str(&j, port_console.version, 256);
    json_put(&j, ",\n  \"exe\": ");
    json_str(&j, exe, 520);
    json_f(&j, ",\n  \"process_bits\": %u,\n  \"tick_hz\": %u,\n  \"os\": ", (u32)sizeof(void *) * 8u, port_console.tick_hz);
    windows_version(&j);
    json_put(&j, ",\n  \"cpu\": ");
    json_str(&j, cpu, sizeof cpu);
    json_f(&j, ",\n  \"cpu_threads\": %lu,\n  \"ram_mb\": %llu,\n  \"ram_free_mb\": %llu,\n  \"gpu\": ", si.dwNumberOfProcessors,
           mem.ullTotalPhys >> 20, mem.ullAvailPhys >> 20);
    json_str(&j, gfx_adapter_name(), 160);
    if (live)
        json_f(&j, ",\n  \"output\": \"%ux%u\",\n  \"frame_size\": \"%ux%u\"", v.out_w, v.out_h, v.frame_w, v.frame_h);
    json_f(&j, ",\n  \"headless\": %s,\n  \"arguments\": [", host_headless() ? "true" : "false");
    for (int i = 1; i < argc; i++) {
        if (i > 1) json_put(&j, ", ");
        json_str(&j, argv[i], 2048);
    }
    json_put(&j, "]\n}\n");
    *n = j.n;
    return j.p;
}

/* <the log's folder>\peers\*.log: the partners' logs of this session, brought here by Phangrade; the newest few. */
static void peer_logs(SceneBundle *b, const char *log)
{
    struct {
        FILETIME at;
        char name[MAX_PATH];
    } best[PEER_LOGS];
    char dir[560], path[1100], entry[72];
    WIN32_FIND_DATAA d;
    u32 n = 0;
    scene_full_path(log, dir, 520);
    char *cut = strrchr(dir, '\\');
    if (!cut) return;
    strcpy_s(cut, sizeof dir - (size_t)(cut - dir), "\\peers");
    sprintf_s(path, sizeof path, "%s\\*.log", dir);
    void *h = port_find_first_file(path, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        u32 at = n;
        while (at && CompareFileTime(&d.ftLastWriteTime, &best[at - 1].at) > 0) at--;
        if (at >= PEER_LOGS) continue;
        if (n < PEER_LOGS) n++;
        for (u32 i = n - 1; i > at; i--) best[i] = best[i - 1];
        best[at].at = d.ftLastWriteTime;
        strcpy_s(best[at].name, sizeof best[at].name, d.cFileName);
    } while (port_find_next_file(h, &d));
    FindClose(h);
    for (u32 i = 0; i < n; i++) { /* numbered: the files are named after the partners' addresses */
        sprintf_s(path, sizeof path, "%s\\%s", dir, best[i].name);
        sprintf_s(entry, sizeof entry, "logs/peers/peer%u.log", i + 1);
        bundle_log(b, entry, path, PEER_BYTES);
    }
}

void bundle_common(SceneBundle *b, const char *log, int live)
{
    char path[640], env[1024];
    size_t n = 0;
    char *build = build_json(&n, live);
    bundle_mem(b, "config/build.json", build, n, 1);
    sprintf_s(path, sizeof path, "%s\\settings.txt", host_data_folder());
    if (port_file_attributes(path) != INVALID_FILE_ATTRIBUTES) bundle_text(b, "config/settings.txt", path);
    if (scene_env("PHANGRADE_AGENT_CONTEXT", env, sizeof env) && strlen(env) < 600 &&
        port_file_attributes(env) != INVALID_FILE_ATTRIBUTES)
        bundle_text(b, "phangrade-context.md", env);
    if (!log || !log[0]) return;
    bundle_log(b, "logs/port.log", log, 0);
    peer_logs(b, log);
}
