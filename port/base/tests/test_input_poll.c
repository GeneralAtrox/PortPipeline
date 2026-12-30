/* Hidden dummy video, no physical backends. Link input, input_poll, input_device, pad_virtual, pad_style and SDL3 with HITCH_NONE. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "session.h"
#include "game_log.h"
#include "qa_step.h"
#include "live_agent_ipc.h"
#include "rewind.h"
#include "input_priv.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #x, SDL_GetError()); ExitProcess(1); } } while (0)
static DWORD main_tid;
static const char *mode;
const char *host_arg(const char *key) { return !strcmp(key, "--gamepads") ? mode : NULL; }
static HANDLE entered, resume, rumbled;
static volatile LONG block, passes;
static u32 vb;
u32 port_vblank_count(void) { return vb; }
int input_live(void) { return 1; }
void port_log(const char *fmt, ...) { (void)fmt; }
void game_log_line(const char *fmt, ...) { (void)fmt; }

/* Exercise the whole game-thread read with an inert keyboard, no scripts or external sessions. */
u32 input_script_players(void) { return 1; }
u32 input_script_buttons(u32 player, u32 trig[2]) { (void)player; trig[0] = trig[1] = 0; return 0; }
u32 autoload_buttons(u32 *own) { *own = 0; return 0; }
void console_pads_changed(void) { pad_style_poll(); }
void input_kbm_read(const bool *keys, KbmPad *out) { (void)keys; (void)out; }
int input_kbm_menu_is_open(void) { return 0; }
int input_kbm_injected(void) { return 0; }
int input_kbm_game_mouse(PgNativeMouse *out) { (void)out; return 0; }
int live_agent_tools(void) { return 0; }
int live_agent_hotkey(void) { return 0; }
int host_text_drain(char *out, int cap) { (void)out; (void)cap; return 0; }
int port_menu_drain(int *tag, int *index) { (void)tag; (void)index; return 0; }
int session_inputs_deferred(void) { return 0; }
void session_pad(HostPad *pad) { (void)pad; }
int session_pad_other(int p, HostPad *pad, s8 rs[2], int on) { (void)p; (void)pad; (void)rs; return on; }
void session_events_read(SessionEvents *ev) { (void)ev; }
int session_events_replayed(void) { return 0; }
void game_log_pads(const HostPad *pad, unsigned connected) { (void)pad; CHECK(connected == 1); }
void input_ex_note(const HostPad *pad) { (void)pad; }
void input_binds_remap(HostPad *pad) { (void)pad; }
void port_twin_apply(HostPad *pad) { (void)pad; }
void port_pad_stick_apply(HostPad *pad) { (void)pad; }
void rewind_pads(const HostPad *pad, u32 n) { (void)pad; (void)n; }
void port_speed_pads(const HostPad *pad, u32 n) { (void)pad; (void)n; }
u32 qa_step_pads(HostPad *pad, u32 n, s8 right[][2]) { (void)pad; (void)n; (void)right; return 0; }
u32 live_agent_pads(HostPad *pad, u32 n, s8 right[][2], int human)
{
    (void)pad; (void)n; (void)right; (void)human; return 0;
}
#define OPTION(name) int name(const char *arg, const char *value) { (void)arg; (void)value; return 0; }
OPTION(input_bind_option)
OPTION(input_kbm_option)
OPTION(input_script_option)
OPTION(port_speed_option)
OPTION(port_options_option)
OPTION(port_twin_option)

static void SDLCALL update(void *arg)
{
    (void)arg;
    if (GetCurrentThreadId() == main_tid) return;
    InterlockedIncrement(&passes);
    if (InterlockedExchange(&block, 0)) {
        SetEvent(entered);
        CHECK(WaitForSingleObject(resume, 3000) == WAIT_OBJECT_0);
    }
}

static bool SDLCALL motor(void *arg, Uint16 low, Uint16 high)
{
    (void)arg;
    if (low || high) {
        CHECK(GetCurrentThreadId() != main_tid && low == 65535 && high == low);
        SetEvent(rumbled);
    }
    return true;
}

static void live(SDL_Window *window, Uint64 begin)
{
    input_devices_init();
    CHECK(input_sdl_ready() && !pad_virtual_active());
    CHECK(SDL_WasInit(SDL_INIT_GAMEPAD));
    CHECK(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI, true));
    CHECK(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_DIRECTINPUT, true));
    CHECK(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_RAWINPUT, true));
    CHECK(SDL_GetWindowSurface(window) && SDL_UpdateWindowSurface(window));
    CHECK(SDL_GetTicks() - begin < 1000);
    printf("gamepad startup %llu ms\n", (unsigned long long)(SDL_GetTicks() - begin));
    input_poll_modal(1);
    CHECK(SDL_GetHintBoolean(SDL_HINT_AUTO_UPDATE_JOYSTICKS, false));
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.Update = update;
    d.Rumble = motor;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    CHECK(id);
    SDL_Joystick *joy = SDL_OpenJoystick(id);
    CHECK(joy && SDL_SetJoystickVirtualButton(joy, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK(SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, -22000));
    input_poll_modal(0);
    CHECK(!SDL_GetHintBoolean(SDL_HINT_AUTO_UPDATE_JOYSTICKS, true));
    for (int i = 0; i < 200 && !input_poll_menu_pad().a; ++i) Sleep(5);
    input_scan_devices(1);
    CHECK(g_dev_n == 1 && g_dev[0].sample.id == id && g_dev[0].pad);
    CHECK(SDL_GetGamepadType(g_dev[0].pad) == g_dev[0].sample.type);
    CHECK(g_dev[0].sample.state.b & HOST_PAD_A);
    MenuPadSnap menu = input_poll_menu_pad();
    CHECK(menu.dir[2]);
    InterlockedExchange(&block, 1);
    CHECK(WaitForSingleObject(entered, 3000) == WAIT_OBJECT_0);
    /* A grace wait of even 2 ms per sample would cost 256 ms here. */
    ULONGLONG start = GetTickCount64();
    for (int i = 0; i < 128; ++i) {
        HostPad pads[HOST_PADS];
        CHECK(host_pads_read(pads) == 1);
        CHECK(g_dev_n == 1 && input_poll_menu_pad().a);
        CHECK(port_pad_ex_present(0) & HOST_PAD_LB);
        host_pad_rumble(0, 99999, 500);
    }
    CHECK(GetTickCount64() - start < 100 && WaitForSingleObject(rumbled, 0) == WAIT_TIMEOUT);
    SetEvent(resume);
    CHECK(WaitForSingleObject(rumbled, 3000) == WAIT_OBJECT_0);
    input_poll_modal(1);
    LONG before = passes;
    Sleep(40);
    CHECK(passes == before);
    SDL_CloseJoystick(joy);
    CHECK(SDL_DetachVirtualJoystick(id));
    input_poll_modal(0);
    for (int i = 0; i < 200 && input_poll_menu_pad().connected; ++i) Sleep(5);
    input_scan_devices(1);
    CHECK(!g_dev_n && !input_poll_menu_pad().connected);
}

static void virtual_pad(void)
{
    char name[64];
    sprintf_s(name, sizeof name, "test-input-%lu", GetCurrentProcessId());
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 64, name);
    CHECK(h);
    volatile u32 *shm = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, 64);
    CHECK(shm);
    shm[0] = 0x44415056;
    CHECK(pad_virtual_option("--virtual-pad", name) == 2 && pad_virtual_active());
    input_devices_init();
    HostPad pads[HOST_PADS];
    CHECK(host_pads_read(pads) == 1 && !pads[0].buttons);
    for (vb = 1; vb <= 256; ++vb) {
        shm[1] = vb & 1 ? HOST_PAD_X : HOST_PAD_A;
        shm[2] = vb & 1 ? 0x6000 : 0xa000;
        CHECK(host_pads_read(pads) == 1 && pads[0].buttons == shm[1]);
        CHECK(shm[5] == vb && shm[6] == vb + 1);
        CHECK(g_dev_n == 1 && g_dev[0].sample.state.b == shm[1]);
        CHECK(g_dev[0].sample.state.x == (vb & 1 ? 96 : -96));
    }
    UnmapViewOfFile((const void *)shm);
    CloseHandle(h);
}

int main(int argc, char **argv)
{
    if (argc > 1) mode = argv[1];
    g_pads_max = 1;
    main_tid = GetCurrentThreadId();
    entered = CreateEventW(NULL, FALSE, FALSE, NULL);
    resume = CreateEventW(NULL, FALSE, FALSE, NULL);
    rumbled = CreateEventW(NULL, FALSE, FALSE, NULL);
    const char *off[] = {SDL_HINT_JOYSTICK_GAMEINPUT, SDL_HINT_JOYSTICK_WGI, SDL_HINT_XINPUT_ENABLED,
                         SDL_HINT_AUTO_UPDATE_JOYSTICKS, SDL_HINT_AUTO_UPDATE_SENSORS};
    for (size_t i = 0; i < SDL_arraysize(off); ++i) CHECK(SDL_SetHintWithPriority(off[i], "0", SDL_HINT_OVERRIDE));
    CHECK(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    CHECK(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE));
    Uint64 begin = SDL_GetTicks();
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    SDL_Window *window = SDL_CreateWindow("test", 32, 32, SDL_WINDOW_HIDDEN);
    CHECK(window);
    if (mode && !strcmp(mode, "off")) {
        input_devices_init();
        input_devices_init();
        CHECK(input_sdl_ready() && !SDL_WasInit(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD));
        input_poll_modal(1);
        input_poll_modal(0);
        HostPad pads[HOST_PADS];
        CHECK(host_pads_read(pads) == 1 && !g_dev_n);
        CHECK(SDL_GetWindowSurface(window) && SDL_UpdateWindowSurface(window));
        CHECK(SDL_GetTicks() - begin < 1000);
        puts("PASS: keyboard-only, no joystick subsystem, first present");
        return 0;
    }
    if (!mode || !strcmp(mode, "on")) live(window, begin);
    else virtual_pad();
    puts(!pad_virtual_active() ? "PASS: stalled SDL, snapshots, rumble, modal, hotplug" : "PASS: 256 virtual pad barriers");
    return 0;
}
