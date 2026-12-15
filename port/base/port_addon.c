/* Static tables and recorded menu picks follow game_options.c. Only the guest thread runs callbacks. */
#include <string.h>
#include "port_addon.h"
#include "host.h"
#include "session.h"

const PortAddons port_addons_none = {NULL, 0};
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_port_game_addons=_port_addons_none")
#pragma comment(linker, "/alternatename:_port_game_extra_addons=_port_addons_none")
#else
#pragma comment(linker, "/alternatename:port_game_addons=port_addons_none")
#pragma comment(linker, "/alternatename:port_game_extra_addons=port_addons_none")
#endif

typedef struct Entry {
    const PortAddon *a;
    char key[56], label[128];
    int tag, cli, saved, checked;
} Entry;
static Entry entries[PORT_ADDONS_MAX];
static PortMenuItem menu[PORT_ADDONS_MAX];
static unsigned count, slots[64];
static u32 active;
static int loaded, started, forced, listing;

static u32 hash(const char *name)
{
    u32 h = 2166136261u;
    while (*name) h = (h ^ (u8)*name++) * 16777619u;
    return h;
}

static unsigned slot(const char *name)
{
    unsigned k = hash(name) & 63u;
    while (slots[k] && strcmp(entries[slots[k] - 1].a->name, name)) k = (k + 1) & 63u;
    return k;
}

static int offered(unsigned i)
{
    const PortAddon *a = entries[i].a;
    return !forced && !np_current() && !session_replaying() && (!a->available || a->available());
}

static void set(unsigned i, int value)
{
    Entry *e = entries + i;
    e->checked = value;
    if (started && (e->a->flags & PORT_ADDON_LIVE)) port_menu_post(e->tag, value);
}

#define EACH(F) F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9) F(10) F(11) F(12) F(13) F(14) F(15) \
                F(16) F(17) F(18) F(19) F(20) F(21) F(22) F(23) F(24) F(25) F(26) F(27) F(28) F(29) F(30) F(31)
#define WRAP(i) static int get##i(void) { return entries[i].checked; } \
                static void set##i(int v) { set(i, v); } \
                static int ok##i(void) { return offered(i); }
EACH(WRAP)
#define ITEM(i) {NULL, NULL, PORT_MENU_CHECK, NULL, get##i, set##i, NULL, NULL, 0, ok##i, 0},
static const PortMenuItem callbacks[] = {EACH(ITEM)};

static void load(void)
{
    if (loaded) return;
    loaded = 1;
    for (unsigned i = 0; i < port_game_addons.n; ++i)
        if (!port_addon_register(port_game_addons.items[i])) port_log("addons: invalid or duplicate entry %u\n", i);
    for (unsigned i = 0; i < port_game_extra_addons.n; ++i)
        if (!port_addon_register(port_game_extra_addons.items[i])) port_log("addons: invalid or duplicate extra %u\n", i);
}

int port_addon_register(const PortAddon *a)
{
    load();
    if (!a || !a->name || !*a->name || !a->label || !a->init || started || count == PORT_ADDONS_MAX ||
        strlen(a->name) >= sizeof entries[0].key - 6 || strspn(a->name, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(a->name)) return 0;
    Entry *e = entries + count;
    e->tag = (int)(0x7e000000u | (hash(a->name) & 0xffffffu));
    for (unsigned i = 0; i < count; i++) if (entries[i].tag == e->tag) return 0;
    e->a = a;
    e->cli = e->saved = -1;
    snprintf(e->key, sizeof e->key, "addon.%s", a->name);
    snprintf(e->label, sizeof e->label, "%s%s", a->label, a->flags & PORT_ADDON_LIVE ? "" : " (from the next start)");
    menu[count] = callbacks[count];
    menu[count].menu = a->menu ? a->menu : "Game";
    menu[count].label = e->label;
    menu[count].setting = e->key;
    slots[slot(a->name)] = count + 1;
    count++;
    return 1;
}

const PortAddon *port_addon_info(unsigned index) { load(); return index < count ? entries[index].a : NULL; }

/* Save-isolated scripts are user choices, never part of the native defaults. */
static int default_on(const PortAddon *a)
{
    return (a->flags & (PORT_ADDON_SAVE_ISOLATED | PORT_ADDON_MOD_VM | PORT_ADDON_NETPLAY)) ? a->default_on : 1;
}

const PortMenuItem *port_addons_menu(unsigned *n) { load(); *n = count; return menu; }
u32 port_addons_active_mask(void) { return active; }
u32 port_addons_net_mask(void)
{
    u32 mask = active;
    for (unsigned i = 0; i < count; i++)
        if (entries[i].a->flags & PORT_ADDON_UI) mask &= ~(1u << i);
    return mask;
}
const PortAddonNetOps *port_addons_net_ops(void)
{
    for (unsigned i = 0; i < count; i++)
        if ((active >> i & 1) && (entries[i].a->flags & PORT_ADDON_NETPLAY) && entries[i].a->net)
            return entries[i].a->net;
    return NULL;
}
int port_addon_enabled(const char *name)
{
    unsigned n = name ? slots[slot(name)] : 0;
    return n && (active & (1u << (n - 1)));
}

static const char *word(int v) { return v ? "on" : "off"; }
static int parse(const char *s) { return !s ? -1 : !strcmp(s, "on") ? 1 : !strcmp(s, "off") ? 0 : -1; }

int port_addons_option(const char *arg, const char *value)
{
    int saved = !strncmp(arg, "--addon.", 8);
    if (!strcmp(arg, "--list-addons")) return listing = 1;
    if (!strcmp(arg, "--addons") && parse(value) >= 0) {
        if (!parse(value)) forced = 1;
        return 2;
    }
    if (saved || !strcmp(arg, "--addon")) {
        const char *name = saved ? arg + 8 : value ? value : "";
        size_t n = strcspn(name, "=");
        int v = saved ? parse(value) : name[n] ? parse(name + n + 1) : 1;
        load();
        for (unsigned i = 0; i < count && v >= 0; i++) {
            Entry *e = entries + i;
            if (strlen(e->a->name) != n || strncmp(name, e->a->name, n)) continue;
            if (saved) e->saved = v;
            else e->cli = v;
            return 2;
        }
        if (saved) return 2; /* settings from a different build */
    } else if (strcmp(arg, "--addons")) return 0;
    load();
    fprintf(stderr, "Invalid %s %s. Available add-ons:", arg, value ? value : "");
    for (unsigned i = 0; i < count; i++) fprintf(stderr, " %s", entries[i].a->name);
    fputc('\n', stderr);
    return -1;
}

int port_addons_list_requested(void)
{
    if (!listing) return 0;
    load();
    puts("name | default | menu | available | flags | description");
    for (unsigned i = 0; i < count; i++) {
        const PortAddon *a = entries[i].a;
        printf("%s | %s | %s | %s | %u | %s\n", a->name, word(default_on(a)), menu[i].menu,
               word(!a->available || a->available()), a->flags, a->description ? a->description : "");
    }
    return 1;
}

static void apply(unsigned i, int on, const char *why)
{
    const PortAddon *a = entries[i].a;
    u32 bit = 1u << i;
    if (forced) on = 0, why = "forced off by --addons off";
    if (on && !(active & bit)) {
        if (a->available && !a->available()) why = "unavailable";
        else if (!a->init()) why = "init refused";
        else active |= bit;
    } else if (!on && (active & bit)) {
        if (a->shutdown) a->shutdown();
        active &= ~bit;
    }
    port_log("addons: %s = %s (%s)\n", a->name, word((active & bit) != 0), why);
}

void port_addons_init(int play)
{
    if (started) return;
    load();
    started = 1;
    for (unsigned i = 0; i < count; i++) {
        Entry *e = entries + i;
        if (session_replaying()) apply(i, session_marked(e->key), "recording");
        else if (e->cli >= 0) apply(i, e->cli, "command line");
        else if (!play || input_scripted()) apply(i, 0, "check run");
        else if (e->saved >= 0) apply(i, e->saved, "settings");
        else apply(i, default_on(e->a), "default");
        e->checked = port_addon_enabled(e->a->name);
        if (e->checked) session_mark(e->key);
    }
}

/* Settings runs on the game's window thread with presentation locked. Preview
 * here so available() sees the real hooks while the pad loop is suspended.
 * Leave checked alone: the menu setter records the final pick on resume. */
int port_addon_preview(unsigned i, int on)
{
    if (i >= count) return 0;
    u32 bit = 1u << i;
    if (started && (entries[i].a->flags & PORT_ADDON_LIVE) && ((active & bit) != 0) != (on != 0) &&
        !forced && !np_current() && !session_replaying())
        apply(i, on, "Settings");
    return (active & bit) != 0;
}

int port_addon_set(const char *name, int on)
{
    unsigned n = name ? slots[slot(name)] : 0;
    if (!n) return 0;
    if (started && !np_current() && !session_replaying()) {
        apply(n - 1, on, "online screen");
        entries[n - 1].checked = port_addon_enabled(name);
    }
    return port_addon_enabled(name);
}

int port_addons_pick(int tag, int index)
{
    if ((u32)tag >> 24 != 0x7eu) return 0;
    if (np_current()) return 1;
    for (unsigned i = 0; started && i < count; i++)
        if (entries[i].tag == tag && (entries[i].a->flags & PORT_ADDON_LIVE) && (unsigned)index <= 1)
            apply(i, index, "recorded menu pick");
    return 1;
}

void port_addons_reset(void)
{
    for (unsigned i = 0; i < count; i++) if ((active >> i & 1u) && entries[i].a->reset) entries[i].a->reset();
}

void port_addons_shutdown(void)
{
    for (unsigned i = count; i--; ) if (active >> i & 1u) apply(i, 0, "shutdown");
    started = 0;
}
