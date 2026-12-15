#ifndef PORT_ADDON_H
#define PORT_ADDON_H
#include "base.h"
#include "console.h"
#include "netplay_chan.h"
#ifdef __cplusplus
extern "C" {
#endif

#define PORT_ADDONS_MAX 32u
enum { PORT_ADDON_LIVE = 1, PORT_ADDON_SAVE_ISOLATED = 2, PORT_ADDON_MOD_VM = 4, PORT_ADDON_NETPLAY = 8,
       PORT_ADDON_UI = 16 /* screens only: changes nothing a netplay peer could see, so peers need not match */ };
typedef struct PortAddon {
    const char *name, *label, *description, *menu;
    int default_on;
    unsigned flags;
    int (*available)(void);
    int (*init)(void); /* refusal must leave no hooks or other side effects */
    void (*shutdown)(void);
    void (*reset)(void);
    const PortAddonNetOps *net; /* PORT_ADDON_NETPLAY, one authoritative mode per session */
} PortAddon;
typedef struct PortAddons {
    const PortAddon *const *items;
    unsigned n;
} PortAddons;
extern const PortAddons port_game_addons;
extern const PortAddons port_game_extra_addons; /* a second table, registered after it; optional too */
int port_addon_register(const PortAddon *addon);
int port_addons_option(const char *arg, const char *value); /* consumed, or -1 for bad arguments */
int port_addons_list_requested(void);
void port_addons_init(int play_run);
void port_addons_shutdown(void);
void port_addons_reset(void);
int port_addon_preview(unsigned index, int on); /* Settings on the guest thread: returns the actual live state */
int port_addons_pick(int tag, int index);
int port_addon_enabled(const char *name);
u32 port_addons_active_mask(void);
u32 port_addons_net_mask(void); /* the mask without PORT_ADDON_UI add-ons: what netplay peers must share */
/* Turns an add-on on or off for this run, LIVE or not, outside netplay and replays; nothing is saved. Returns the
 * actual state. For a netplay screen: the room restarts from the first blank, where the add-on is reset. */
int port_addon_set(const char *name, int on);
const PortAddonNetOps *port_addons_net_ops(void);
const PortAddon *port_addon_info(unsigned index);
const PortMenuItem *port_addons_menu(unsigned *count);
/* The players the game reads now (host controllers, netplay seats): game.json pads unless the game defines it, as an
 * add-on that adds players does to keep the original count while it is off. Fixed for a run (base/input_device.c). */
int port_game_max_pads(void);

#ifdef __cplusplus
}
#endif
#endif
