/* Observe the Core's seat assignment, including hotplug, instead of guessing
 * from the SDL enumeration order. A raw USB adapter can be labelled by hand. */
#include "input_priv.h"

enum HitzDevice {
    GENERIC_PAD, KEYBOARD_PAD, XBOX360_PAD, XBOXONE_PAD, PS3_PAD, PS4_PAD, PS5_PAD,
    SWITCH_PAD, LEFT_PAD, RIGHT_PAD, PAIR_PAD, CUBE_PAD, HITZ_DEVICES
};
static const char *const device_names[] = {
    "generic", "keyboard", "xbox360", "xboxone", "ps3", "ps4", "ps5",
    "switch_pro", "joycon_left", "joycon_right", "joycon_pair", "gamecube"
};
_Static_assert(_countof(device_names) == HITZ_DEVICES, "device catalogue");

static int forced_style;
static unsigned overrides[4];

static void hitz_device_options(void)
{
    const char *style = host_arg("--pad-style");
    forced_style = style && strcmp(style, "auto");
    char list[128] = {0};
    size_t size;
    if (getenv_s(&size, list, sizeof list, "DP_HITZ_DEVICES")) list[0] = 0;
    char *next = list;
    for (unsigned seat = 0; seat < 4; ++seat) {
        overrides[seat] = HITZ_DEVICES;
        if (!next) continue;
        char *key = next;
        next = strchr(key, ',');
        if (next) *next++ = 0;
        for (unsigned i = 0; i < HITZ_DEVICES; ++i)
            if (!strcmp(key, device_names[i])) overrides[seat] = i;
    }
}

static unsigned hitz_family(SDL_GamepadType type)
{
    switch (type) {
    case SDL_GAMEPAD_TYPE_XBOX360: return XBOX360_PAD;
    case SDL_GAMEPAD_TYPE_XBOXONE: return XBOXONE_PAD;
    case SDL_GAMEPAD_TYPE_PS3: return PS3_PAD;
    case SDL_GAMEPAD_TYPE_PS4: return PS4_PAD;
    case SDL_GAMEPAD_TYPE_PS5: return PS5_PAD;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: return SWITCH_PAD;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: return LEFT_PAD;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: return RIGHT_PAD;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PAIR_PAD;
    case SDL_GAMEPAD_TYPE_GAMECUBE: return CUBE_PAD;
    default: return GENERIC_PAD;
    }
}

static unsigned hitz_device(unsigned seat)
{
    if (overrides[seat] < HITZ_DEVICES) return overrides[seat];
    for (int i = 0; i < g_dev_n; ++i) {
        const HostDevice *dev = &g_dev[i];
        if (dev->player == (int)seat)
            return dev->pad ? hitz_family(SDL_GetGamepadType(dev->pad)) : GENERIC_PAD;
    }
    return seat ? GENERIC_PAD : KEYBOARD_PAD;
}
