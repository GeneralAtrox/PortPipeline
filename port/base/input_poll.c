/* A single owner for SDL devices. No driver call is made while a reader lock is held. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "input_priv.h"
#include "host.h"

#define STICK_DEAD 12
typedef struct Device {
    SDL_Gamepad *pad;
    SDL_Joystick *joy;
    PollDeviceSnap sample;
} Device;
static Device devices[MAX_DEVICES];
static int count;
static SDL_JoystickID g_failed[MAX_DEVICES];
static int g_failed_n;

static const struct {
    SDL_GamepadButton button;
    u32 bit;
} g_pad_map[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, HOST_PAD_A},       {SDL_GAMEPAD_BUTTON_EAST, HOST_PAD_B},
    {SDL_GAMEPAD_BUTTON_WEST, HOST_PAD_X},        {SDL_GAMEPAD_BUTTON_NORTH, HOST_PAD_Y},
    {SDL_GAMEPAD_BUTTON_START, HOST_PAD_START},   {SDL_GAMEPAD_BUTTON_DPAD_UP, HOST_PAD_UP},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, HOST_PAD_DOWN}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, HOST_PAD_LEFT},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, HOST_PAD_RIGHT}, {SDL_GAMEPAD_BUTTON_MISC1, HOST_PAD_SHARE},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, HOST_PAD_LB}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, HOST_PAD_RB},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, HOST_PAD_L3},  {SDL_GAMEPAD_BUTTON_RIGHT_STICK, HOST_PAD_R3},
    {SDL_GAMEPAD_BUTTON_BACK, HOST_PAD_BACK},      {SDL_GAMEPAD_BUTTON_GUIDE, HOST_PAD_GUIDE},
};

static int stick(Sint16 v)
{
    int s = v / 256; /* -128..127 */
    return abs(s) < STICK_DEAD ? 0 : s;
}

static int trigger(Sint16 v) { return v <= 0 ? 0 : (v * 255 + 16383) / 32767; }

static int joy_button(SDL_Joystick *j, int n, int i) { return i < n && SDL_GetJoystickButton(j, i); }

/* One device's state now. */
static PadState read_device(const Device *d, MenuPadSnap *menu)
{
    PadState s = {0};
    if (d->pad) {
        menu->connected = true;
        bool buttons[SDL_GAMEPAD_BUTTON_COUNT];
        for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
            buttons[i] = SDL_GetGamepadButton(d->pad, (SDL_GamepadButton)i);
            menu->button[i] |= buttons[i];
        }
        Sint16 axis[SDL_GAMEPAD_AXIS_COUNT];
        for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i) {
            int v = axis[i] = SDL_GetGamepadAxis(d->pad, (SDL_GamepadAxis)i);
            int *max_value = &menu->axis[i][v > 0];
            if (abs(v) > *max_value) *max_value = abs(v);
        }
        for (size_t i = 0; i < sizeof g_pad_map / sizeof g_pad_map[0]; i++)
            if (buttons[g_pad_map[i].button]) s.b |= g_pad_map[i].bit;
        menu->dir[0] |= (s.b & HOST_PAD_UP) != 0 || axis[SDL_GAMEPAD_AXIS_LEFTY] < -20000;
        menu->dir[1] |= (s.b & HOST_PAD_DOWN) != 0 || axis[SDL_GAMEPAD_AXIS_LEFTY] > 20000;
        menu->dir[2] |= (s.b & HOST_PAD_LEFT) != 0 || axis[SDL_GAMEPAD_AXIS_LEFTX] < -20000;
        menu->dir[3] |= (s.b & HOST_PAD_RIGHT) != 0 || axis[SDL_GAMEPAD_AXIS_LEFTX] > 20000;
        menu->a |= (s.b & HOST_PAD_A) != 0;
        menu->b |= (s.b & HOST_PAD_B) != 0;
        menu->guide |= (s.b & HOST_PAD_GUIDE) != 0;
        s.x = stick(axis[SDL_GAMEPAD_AXIS_LEFTX]);
        s.y = stick(axis[SDL_GAMEPAD_AXIS_LEFTY]);
        {
            int rx = stick(axis[SDL_GAMEPAD_AXIS_RIGHTX]), ry = stick(axis[SDL_GAMEPAD_AXIS_RIGHTY]);
            s.rx = rx;
            s.ry = ry;
            if (rx < -RS_ON) s.b |= HOST_PAD_RS_LEFT;
            if (rx > RS_ON) s.b |= HOST_PAD_RS_RIGHT;
            if (ry < -RS_ON) s.b |= HOST_PAD_RS_UP;
            if (ry > RS_ON) s.b |= HOST_PAD_RS_DOWN;
        }
        s.l = trigger(axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER]);
        s.r = trigger(axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER]);
    } else {
        static const u32 face[] = {HOST_PAD_A, HOST_PAD_B, HOST_PAD_X, HOST_PAD_Y};
        SDL_Joystick *j = d->joy;
        int nb = SDL_GetNumJoystickButtons(j), axes = SDL_GetNumJoystickAxes(j);
        for (int i = 0; i < 4; i++)
            if (joy_button(j, nb, i)) s.b |= face[i];
        if (joy_button(j, nb, nb >= 10 ? 9 : 7)) s.b |= HOST_PAD_START;
        if (SDL_GetNumJoystickHats(j) > 0) {
            Uint8 h = SDL_GetJoystickHat(j, 0);
            s.b |= (h & SDL_HAT_UP ? HOST_PAD_UP : 0u) | (h & SDL_HAT_DOWN ? HOST_PAD_DOWN : 0u) |
                   (h & SDL_HAT_LEFT ? HOST_PAD_LEFT : 0u) | (h & SDL_HAT_RIGHT ? HOST_PAD_RIGHT : 0u);
        }
        s.x = axes >= 2 ? stick(SDL_GetJoystickAxis(j, 0)) : 0;
        s.y = axes >= 2 ? stick(SDL_GetJoystickAxis(j, 1)) : 0;
        s.l = joy_button(j, nb, 4) ? 255 : 0;
        s.r = joy_button(j, nb, 5) ? 255 : 0;
    }
    return s;
}

static void open_device(SDL_JoystickID id)
{
    Device *d = &devices[count];
    const char *name = SDL_GetJoystickNameForID(id);
    *d = (Device){0};
    d->sample.id = id;
    if (SDL_IsGamepad(id)) d->pad = SDL_OpenGamepad(id);
    if (d->pad) {
        d->sample.mapped = 1;
        d->sample.type = (SDL_GetGamepadType)(d->pad);
        d->sample.style = input_device_style(id);
        for (size_t i = 0; i < SDL_arraysize(g_pad_map); ++i)
            if (SDL_GamepadHasButton(d->pad, g_pad_map[i].button))
                d->sample.have |= g_pad_map[i].bit & HOST_PAD_MODERN;
        if (SDL_GamepadHasAxis(d->pad, SDL_GAMEPAD_AXIS_RIGHTX) && SDL_GamepadHasAxis(d->pad, SDL_GAMEPAD_AXIS_RIGHTY))
            d->sample.have |= HOST_PAD_RS_UP | HOST_PAD_RS_DOWN | HOST_PAD_RS_LEFT | HOST_PAD_RS_RIGHT;
    } else d->joy = SDL_OpenJoystick(id);
    if (!d->pad && !d->joy) {
        if (g_failed_n < MAX_DEVICES) {
            g_failed[g_failed_n++] = id;
            port_log("input: cannot open \"%s\": %s\n", name ? name : "?", SDL_GetError());
        }
        return;
    }
    snprintf(d->sample.desc, sizeof d->sample.desc, "%s \"%s\" (%04x:%04x%s)",
             d->pad ? "gamepad" : "joystick with no gamepad mapping (generic layout)", name ? name : "?",
             SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id),
             SDL_IsJoystickVirtual(id) ? ", virtual" : "");
    port_log("input: %s, device %u\n", d->sample.desc, (unsigned)id);
    ++count;
}

static void close_device(Device *d)
{
    if (d->pad) SDL_CloseGamepad(d->pad);
    else SDL_CloseJoystick(d->joy);
}

static void discover(void)
{
    for (int i = count - 1; i >= 0; --i) {
        Device *d = &devices[i];
        if (d->pad ? SDL_GamepadConnected(d->pad) : SDL_JoystickConnected(d->joy)) continue;
        port_log("input: device %u disconnected\n", (unsigned)d->sample.id);
        close_device(d);
        *d = devices[--count];
    }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&n);
    for (int i = 0; ids && i < n && count < MAX_DEVICES; i++) {
        int known = 0;
        for (int k = 0; k < count; k++) known |= devices[k].sample.id == ids[i];
        for (int k = 0; k < g_failed_n; k++) known |= g_failed[k] == ids[i];
        if (!known) open_device(ids[i]);
    }
    SDL_free(ids);
}

static SRWLOCK snap_lock = SRWLOCK_INIT, control = SRWLOCK_INIT;
static CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
static HANDLE wake, worker;
static volatile LONG dirty = 1, started;
static int paused, parked, stopping;
static u64 requested, completed;
static MenuPadSnap menu;
static PollDeviceSnap snapshot[MAX_DEVICES];
static int published;
typedef struct Motor { SDL_JoystickID id; Uint16 strength; u32 ms; } Motor;
static Motor pending[MAX_DEVICES];

static bool SDLCALL hotplug(void *unused, SDL_Event *event)
{
    (void)unused;
    if (event->type == SDL_EVENT_JOYSTICK_ADDED || event->type == SDL_EVENT_JOYSTICK_REMOVED) {
        InterlockedExchange(&dirty, 1);
        SetEvent(wake);
    }
    return true;
}

/* Coalesce per instance, including stops. An old command cannot follow a player to a new pad. */
void input_poll_rumble(SDL_JoystickID id, Uint16 strength, u32 ms)
{
    AcquireSRWLockExclusive(&control);
    for (int i = 0; i < MAX_DEVICES; ++i) {
        if (pending[i].id && pending[i].id != id) continue;
        pending[i] = (Motor){id, strength, ms};
        break;
    }
    ReleaseSRWLockExclusive(&control);
    SetEvent(wake);
}

static void poll_once(int inject)
{
    MenuPadSnap next = {0};
    if (inject) pad_virtual_tick();
    SDL_UpdateGamepads();
    if (InterlockedExchange(&dirty, 0)) discover();
    for (int i = 0; i < count; ++i) devices[i].sample.state = read_device(&devices[i], &next);
    AcquireSRWLockExclusive(&snap_lock);
    for (int i = 0; i < count; ++i) snapshot[i] = devices[i].sample;
    published = count;
    menu = next;
    ReleaseSRWLockExclusive(&snap_lock);
}

static DWORD WINAPI poll_main(void *unused)
{
    (void)unused;
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    HANDLE wait[] = {wake, timer};
    pad_virtual_init();
    for (;;) {
        Motor commands[MAX_DEVICES];
        AcquireSRWLockExclusive(&control);
        while (paused && !stopping) {
            parked = 1;
            WakeAllConditionVariable(&changed);
            SleepConditionVariableSRW(&changed, &control, INFINITE, 0);
        }
        parked = 0;
        u64 ticket = requested;
        int quit = stopping;
        memcpy(commands, pending, sizeof pending);
        memset(pending, 0, sizeof pending);
        ReleaseSRWLockExclusive(&control);
        if (quit) break;
        LARGE_INTEGER due;
        due.QuadPart = -20000; /* 2 ms from pass start, independent of the Windows system timer period */
        int armed = timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
        poll_once(ticket != completed);
        AcquireSRWLockExclusive(&control);
        completed = ticket;
        WakeAllConditionVariable(&changed);
        ReleaseSRWLockExclusive(&control);
        for (int k = 0; k < MAX_DEVICES && commands[k].id; ++k) {
            Motor m = commands[k];
            for (int i = 0; i < count; ++i) {
                Device *d = &devices[i];
                if (d->sample.id != m.id) continue;
                if (d->pad) SDL_RumbleGamepad(d->pad, m.strength, m.strength, m.ms);
                else SDL_RumbleJoystick(d->joy, m.strength, m.strength, m.ms);
            }
        }
        if (armed) WaitForMultipleObjects(2, wait, FALSE, INFINITE);
        else WaitForSingleObject(wake, 2);
    }
    if (timer) CloseHandle(timer);
    while (count) close_device(&devices[--count]);
    pad_virtual_close();
    return 0;
}

int input_poll_snapshot(PollDeviceSnap *out)
{
    if (pad_virtual_active() && input_sdl_ready() && worker) {
        AcquireSRWLockExclusive(&control);
        if (!paused && !stopping) {
            u64 ticket = ++requested;
            SetEvent(wake);
            while (completed < ticket && !paused && !stopping)
                SleepConditionVariableSRW(&changed, &control, INFINITE, 0);
            if (completed >= ticket) pad_virtual_complete();
        }
        ReleaseSRWLockExclusive(&control);
    }
    AcquireSRWLockShared(&snap_lock);
    int n = published;
    memcpy(out, snapshot, (size_t)n * sizeof *out);
    ReleaseSRWLockShared(&snap_lock);
    return n;
}

MenuPadSnap input_poll_menu_pad(void)
{
    AcquireSRWLockShared(&snap_lock);
    MenuPadSnap result = menu;
    ReleaseSRWLockShared(&snap_lock);
    return result;
}

void input_poll_modal(int pause)
{
    if (!input_sdl_ready() || !worker) return;
    if (!pause) SDL_SetHintWithPriority(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0", SDL_HINT_OVERRIDE);
    AcquireSRWLockExclusive(&control);
    paused = pause;
    SetEvent(wake);
    WakeAllConditionVariable(&changed);
    while (pause && !parked && !stopping) SleepConditionVariableSRW(&changed, &control, INFINITE, 0);
    ReleaseSRWLockExclusive(&control);
    if (pause) SDL_SetHintWithPriority(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "1", SDL_HINT_OVERRIDE);
}

int input_sdl_ready(void) { return started != 0; }

static void stop_poll(void)
{
    InterlockedExchange(&started, 0);
    SDL_RemoveEventWatch(hotplug, NULL);
    AcquireSRWLockExclusive(&control);
    stopping = 1;
    SetEvent(wake);
    WakeAllConditionVariable(&changed);
    ReleaseSRWLockExclusive(&control);
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
    CloseHandle(wake);
}

static void start_poll(void)
{
    /* SDL requires main-thread init. Avoid opening every HID interface
     * (including keyboards) and blocking DirectInput enumeration here. Keep
     * XInput, Windows.Gaming.Input, virtual pads and hotplug. Opt legacy
     * controllers back in with SDL environment hints before launch. */
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_DIRECTINPUT, "0", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_RAWINPUT, "0", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_WGI, "1", SDL_HINT_DEFAULT);
#ifdef SDL_HINT_JOYSTICK_GAMEINPUT_RAW
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_GAMEINPUT_RAW, "0", SDL_HINT_DEFAULT);
#endif
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        port_log("input: cannot start gamepads: %s\n", SDL_GetError());
        return;
    }
    wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (wake && SDL_AddEventWatch(hotplug, NULL)) {
        worker = CreateThread(NULL, 0, poll_main, NULL, 0, NULL);
        if (worker) {
            atexit(stop_poll);
            return;
        }
        SDL_RemoveEventWatch(hotplug, NULL);
    }
    if (wake) CloseHandle(wake);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    port_log("input: cannot start controller polling\n");
}

void input_devices_init(void)
{
    if (input_sdl_ready()) return;
    const char *mode = host_arg("--gamepads");
    if (!mode || strcmp(mode, "off")) start_poll();
    /* Publish keyboard readiness even on a keyboard-only launch or driver failure.
     * Virtual-pad barriers and modal handoffs require an actual worker. */
    InterlockedExchange(&started, 1);
}

static unsigned axis_hz, received;
static Uint64 axis_start, axes;

int input_axis_active(void) { return axis_hz != 0; }

int input_axis_option(const char *arg, const char *value)
{
    if (!value || (strcmp(arg, "--axis-hz") && strcmp(arg, "--stress-axis-hz"))) return 0;
    unsigned long hz = strtoul(value, NULL, 10);
    axis_hz = hz <= 1000 ? hz : 0;
    return 2;
}

void input_axis_push(void)
{
    if (!axis_hz) return;
    if (!axis_start) axis_start = SDL_GetTicksNS();
    Uint64 due = (SDL_GetTicksNS() - axis_start) * axis_hz / 1000000000 + 1;
    if (due > axes + 256) axes = due - 256;
    for (; axes < due; ++axes) {
        SDL_Event axis = {0};
        axis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        axis.gaxis.value = (Sint16)(axes * 997);
        if (!SDL_PushEvent(&axis)) break;
    }
}

void input_axis_event(const SDL_Event *e)
{
    if (axis_hz && e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && !e->gaxis.which && ++received % axis_hz == 0)
        port_log("input stress: axis event %u\n", received);
}
