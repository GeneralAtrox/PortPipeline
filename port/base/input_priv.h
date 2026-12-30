/* The worker alone holds SDL handles. The reader owns player assignment and the phantom-pad filter. */
#ifndef PORT_INPUT_PRIV_H
#define PORT_INPUT_PRIV_H
#include <SDL3/SDL.h>
#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_DEVICES 16
#define NO_PLAYER (-1)
#define RS_ON 64

typedef struct PadState {
    u32 b;
    int x, y, l, r;
    int rx, ry; /* the right stick */
} PadState;

typedef struct PollDeviceSnap {
    SDL_JoystickID id;
    SDL_GamepadType type;
    int mapped, style;
    u32 have;
    char desc[128];
    PadState state;
} PollDeviceSnap;

typedef struct MenuPadSnap {
    bool dir[4], a, b, guide, connected;
    bool button[SDL_GAMEPAD_BUTTON_COUNT];
    int axis[SDL_GAMEPAD_AXIS_COUNT][2]; /* magnitude in each direction */
} MenuPadSnap;

typedef struct HostDevice {
    PollDeviceSnap sample;
    const SDL_GamepadType *pad; /* legacy device-type queries see only the copied type */
    int player, seen, live;
    PadState first;
} HostDevice;

#ifndef __cplusplus
/* Existing C consumers use SDL_GetGamepadType(dev->pad). Keep that source interface
 * without publishing an SDL handle that could be closed at any time. */
static inline SDL_GamepadType input_cached_type(const SDL_GamepadType *type) { return *type; }
#define SDL_GetGamepadType(p) _Generic((p), const SDL_GamepadType *: input_cached_type, default: SDL_GetGamepadType)(p)
#endif

extern HostDevice g_dev[MAX_DEVICES];
extern int g_dev_n, g_pads_max;
int port_game_max_pads(void);
int input_sdl_ready(void);
void input_scan_devices(int pads_max);
int input_device_style(SDL_JoystickID id);
void pad_virtual_init(void);
void pad_virtual_complete(void);
void pad_virtual_close(void);
int pad_virtual_active(void);
void input_poll_modal(int pause);
MenuPadSnap input_poll_menu_pad(void);
void input_poll_rumble(SDL_JoystickID id, Uint16 strength, u32 ms);
int input_poll_snapshot(PollDeviceSnap *out);

int input_axis_option(const char *arg, const char *value);
int input_axis_active(void);
void input_axis_push(void);
void input_axis_event(const SDL_Event *event);

#ifdef __cplusplus
}
#endif
#endif
