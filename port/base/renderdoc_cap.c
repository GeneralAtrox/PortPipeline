/* Headless RenderDoc captures (renderdoc_cap.h). RenderDoc's in-application API is reached through the
 * RENDERDOC_GetAPI export of renderdoc.dll, loaded before the Direct3D 11 device is made so RenderDoc wraps it:
 * the x64 DLL for 64-bit ports, RenderDoc's x86 folder for 32-bit ones (PHANGRADE_RENDERDOC_DLL overrides). Its crash
 * handler is unloaded at once, so the base's own stays in charge, and its overlay is off. Only the API table's slots
 * up to EndFrameCapture are used; they keep their places in every 1.x version from 1.0 on.
 *
 * Nearest existing: frame_capture.c (Copy agent prompt's frame records) - the kit's own records and PNGs of a frame;
 * this hands one frame to RenderDoc for its full replay (every resource, shader and state, event by event). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "renderdoc_cap.h"

#define RDC_VERSION_1_6_0 10600
#define RDC_OPT_API_VALIDATION 2
#define RDC_OPT_REF_ALL 8
#define RDC_OPT_SAVE_INITIALS 9
#define RDC_OPT_ALL_CMD_LISTS 10

typedef int(__cdecl *RdcGetApi)(int version, void **out);
typedef struct RdcApi { /* RENDERDOC_API_1_6_0, by slot */
    void *get_version;
    int(__cdecl *set_option_u32)(int option, u32 value);
    void *set_option_f32, *get_option_u32, *get_option_f32, *focus_keys, *capture_keys, *get_overlay;
    void(__cdecl *mask_overlay)(u32 and_mask, u32 or_mask);
    void *remove_hooks;
    void(__cdecl *unload_crash_handler)(void);
    void(__cdecl *set_path_template)(const char *path);
    void *get_path_template;
    u32(__cdecl *num_captures)(void);
    u32(__cdecl *get_capture)(u32 index, char *path, u32 *length, unsigned long long *timestamp);
    void *trigger, *connected, *launch_ui, *active_window;
    void(__cdecl *start)(void *device, void *window);
    u32(__cdecl *capturing)(void);
    u32(__cdecl *end)(void *device, void *window);
} RdcApi;

static RdcApi *s_api;
static void *s_dev;
static u32 s_frames[16], s_nframes, s_present, s_active;
static char s_dir[MAX_PATH] = "rdc";

int rdc_option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!strcmp(arg, "--rdc-frames")) {
        for (const char *p = value; *p && s_nframes < 16u; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
            if (atoi(p) > 0) s_frames[s_nframes++] = (u32)atoi(p);
        return 2;
    }
    if (!strcmp(arg, "--rdc-dir")) return snprintf(s_dir, sizeof s_dir, "%s", value), 2;
    return 0;
}

static int wanted(u32 frame)
{
    for (u32 i = 0; i < s_nframes; i++)
        if (s_frames[i] == frame) return 1;
    return 0;
}

void rdc_pre_device_init(void)
{
    char dll[MAX_PATH];
    HMODULE m;
    RdcGetApi get;
    if (!s_nframes || s_api) return;
    if (!GetEnvironmentVariableA("PHANGRADE_RENDERDOC_DLL", dll, sizeof dll)) {
        char pf[MAX_PATH]; /* the machine's own Program Files, not a path written here */
        DWORD n = GetEnvironmentVariableA("ProgramFiles", pf, sizeof pf);
        if (!n || n >= sizeof pf) return;
        snprintf(dll, sizeof dll, "%s\\RenderDoc\\%s", pf, sizeof(void *) == 8 ? "renderdoc.dll" : "x86\\renderdoc.dll");
    }
    m = GetModuleHandleA("renderdoc.dll");
    if (!m) m = LoadLibraryA(dll);
    get = m ? (RdcGetApi)(void *)GetProcAddress(m, "RENDERDOC_GetAPI") : NULL;
    if (!get || !get(RDC_VERSION_1_6_0, (void **)&s_api) || !s_api) {
        port_log("rdc: RenderDoc not loaded from %s: no captures\n", dll);
        s_api = NULL, s_nframes = 0;
        return;
    }
    s_api->unload_crash_handler();
    s_api->mask_overlay(0, 0);
    s_api->set_option_u32(RDC_OPT_REF_ALL, 1), s_api->set_option_u32(RDC_OPT_SAVE_INITIALS, 1);
    s_api->set_option_u32(RDC_OPT_ALL_CMD_LISTS, 1), s_api->set_option_u32(RDC_OPT_API_VALIDATION, 0);
    CreateDirectoryA(s_dir, NULL);
    char path[MAX_PATH + 8];
    snprintf(path, sizeof path, "%s\\frame", s_dir);
    s_api->set_path_template(path);
    port_log("rdc: RenderDoc loaded (%s); capturing %u frame(s) into %s\n", dll, s_nframes, s_dir);
}

static void start(u32 frame)
{
    if (!s_api || !s_dev || !wanted(frame)) return;
    s_api->start(s_dev, NULL);
    s_active = frame;
}

void rdc_post_device_init(void *device)
{
    if (!s_api) return;
    s_dev = device;
    start(1u);
}

/* qa_step.c's hooks in the kits' drawing and vblank code, for a host built without it (the GPU replay programs). */
int qa_no_skip_draw(void) { return 0; }
void qa_no_vblank(void) {}
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_qa_step_skip_draw=_qa_no_skip_draw")
#pragma comment(linker, "/alternatename:_qa_step_vblank=_qa_no_vblank")
#else
#pragma comment(linker, "/alternatename:qa_step_skip_draw=qa_no_skip_draw")
#pragma comment(linker, "/alternatename:qa_step_vblank=qa_no_vblank")
#endif

int rdc_is_capturing(void) { return s_active != 0; }

void rdc_frame_end(void)
{
    if (!s_api) return;
    s_present++;
    if (s_active == s_present) {
        char got[MAX_PATH], want[MAX_PATH + 32];
        u32 len = sizeof got, n;
        unsigned long long when;
        int ok = (int)s_api->end(s_dev, NULL);
        n = s_api->num_captures();
        snprintf(want, sizeof want, "%s\\frame_%05u.rdc", s_dir, s_present);
        if (ok && n && s_api->get_capture(n - 1u, got, &len, &when) && MoveFileExA(got, want, MOVEFILE_REPLACE_EXISTING))
            port_log("rdc: wrote %s\n", want);
        else port_log("rdc: frame %u not captured (%s)\n", s_present, ok ? "no file" : "EndFrameCapture failed");
        s_active = 0;
    }
    start(s_present + 1u);
}
