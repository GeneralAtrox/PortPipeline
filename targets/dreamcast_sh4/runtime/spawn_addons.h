/* Spawn's recovered wrappers cache individual switches on first use.
 * Group them by menu choice so the shared 256-byte session mark buffer
 * still has room for the game's own marks, clock and input events. */
#ifndef DC_SPAWN_ADDONS_H
#define DC_SPAWN_ADDONS_H
#include "session.h"
#include "base.h"

enum SpawnGroup { SP_BOOT, SP_GRID, SP_MENU, SP_RULES, SP_SEATS, SP_BLACK, SP_ART, SP_GROUPS };
static int spawn_init(void) { return 1; }
#define SPAWN_ADDON(id, label, help) {id, label, help, "Game", 1, 0, NULL, spawn_init, NULL, NULL}
static const PortAddon spawn_groups[SP_GROUPS] = {
    SPAWN_ADDON("boot", "Faster startup", "Shorten loading, skip card prompts and allow skipping intro logos."),
    SPAWN_ADDON("grid", "Full character roster", "Offer every fighter and show campaign marks without granting unlocks."),
    SPAWN_ADDON("menu", "Expanded menus and controls", "Add menu music, back navigation, camera adjustment, vibration defaults and button labels."),
    SPAWN_ADDON("rules", "Expanded versus and final stage", "Offer eight fighters in versus and adjust the final boss timing and pickups."),
    SPAWN_ADDON("seats", "Controllers 5-8", "In eight-fighter versus, use pads 5-8 before selection ends to claim random fighters. Unclaimed slots stay CPU."),
    SPAWN_ADDON("blackbrim", "Black Brimstone", "Clear Campaign with Curse Sub, then hold L and R and press A on Brimstone in versus."),
    SPAWN_ADDON("hd_art", "HD artwork", "Use the HD title, menus, medallions and comic panels by default.")
};
#undef SPAWN_ADDON

typedef struct SpawnSwitch {
    enum SpawnGroup group;
    char *option, *on, *off;
} SpawnSwitch;

/* The indices are saved in the session option mask. Append new entries. */
static const SpawnSwitch spawn_switches[] = {
    {SP_BOOT, "--loading-splash", "on", "off"},
    {SP_BOOT, "--card-screens", "skip", "show"},
    {SP_BOOT, "--logo-skip", "on", "off"},
    {SP_GRID, "--all-characters", "on", "off"},
    {SP_GRID, "--select-marks", "on", "off"},
    {SP_MENU, "--chord-names", "on", "off"},
    {SP_MENU, "--menu-extras", "on", "off"},
    {SP_MENU, "--select-back", "on", "off"},
    {SP_MENU, "--gallery-back", "on", "off"},
    {SP_MENU, "--camera-value", "on", "off"},
    {SP_MENU, "--vibrate-default", "on", "off"},
    {SP_RULES, "--gameplay-tweaks", "on", "off"},
    {SP_RULES, "--players-step", "on", "off"},
    {SP_SEATS, "--extra-pads", "on", "off"},
    {SP_BLACK, "--black-brimstone", "on", "off"}
};
#define SPAWN_COUNT (sizeof spawn_switches / sizeof spawn_switches[0])

static int spawn_legacy, spawn_retail;
static char **spawn_args;

static int spawn_register(void)
{
    /* A future game-side registry supersedes the recovered switches. */
    if (strcmp(PORT_GAME_ID, "spawn") || port_game_addons.n) return 1;
    spawn_legacy = 1;
    for (int i = 0; i < SP_GROUPS; i++)
        if (!port_addon_register(&spawn_groups[i])) return 0;
    return 1;
}

static const SpawnSwitch *spawn_find(const char *arg)
{
    for (size_t i = 0; i < SPAWN_COUNT; i++)
        if (!strcmp(arg, spawn_switches[i].option)) return &spawn_switches[i];
    return NULL;
}

static void spawn_option(const char *arg, const char *value)
{
    if (!spawn_legacy) return;
    if (!strncmp(arg, "--lockstep", 10) || (!strcmp(arg, "--addons") && value && !strcmp(value, "off")))
        spawn_retail = 1;
}

/* Some wrappers stop scanning after the first 'off'. Replace every alias,
 * including duplicates, in a separate argv. Leave the host's own argv and
 * restart command intact. This view lives for the game process. */
static int spawn_apply(void)
{
    if (!spawn_legacy) return 1;
    int argc, n = 0, mask = 0;
    char *const *argv = host_args(&argc);
    spawn_args = calloc((size_t)argc + 2 * SPAWN_COUNT + 5, sizeof *spawn_args);
    if (!spawn_args) return 0;
    for (int i = 0; i < argc; i++) {
        if (i && spawn_find(argv[i])) {
            if (i + 1 < argc) ++i;
            continue;
        }
        spawn_args[n++] = argv[i];
    }
    for (size_t i = 0; i < SPAWN_COUNT; i++) {
        const SpawnSwitch *s = &spawn_switches[i];
        const char *value = host_arg(s->option);
        int enabled = port_addon_enabled(spawn_groups[s->group].name);
        /* Before the registry, most switches defaulted on, but the menu
         * recorded its individual picks. A recorded mask below supersedes
         * these defaults for newer sessions. */
        if (session_replaying())
            enabled = s->group == SP_BOOT || s->group == SP_GRID || !strcmp(s->option, "--chord-names") ||
                      !strcmp(s->option, "--gameplay-tweaks") || session_marked(s->option + 2);
        if (value) enabled = strcmp(value, s->off) != 0;
        if (enabled) mask |= 1 << i;
    }
    /* Save even a partial group chosen with the original CLI switches.
     * A forced retail comparison always wins, including during replay. */
    mask = port_play_option("spawn-switches", spawn_retail ? 0 : mask);
    if (spawn_retail) mask = 0;
    for (size_t i = 0; i < SPAWN_COUNT; i++) {
        const SpawnSwitch *s = &spawn_switches[i];
        spawn_args[n++] = s->option;
        spawn_args[n++] = (mask & (1 << i)) ? s->on : s->off;
    }
    /* The versus wrapper also consults a saved setting independently of
     * the selection screen. Never let a previous eight-player pick leak. */
    if (spawn_retail || (!session_replaying() && !port_addon_enabled("rules") && !host_arg("--fighters"))) {
        spawn_args[n++] = "--fighters";
        spawn_args[n++] = "4";
    }
    /* The HD pack overlays the pad icons. Keep explicit Display menu choices. */
    const char *pack = host_arg("--texture-pack");
    if (!spawn_retail && !pack) {
        if (port_addon_enabled(spawn_groups[SP_ART].name))
            gfx_option("--texture-pack", "HD art");
        else if (!host_fixed_clock())
            gfx_option("--texture-pack", "on");
    }
    /* Tell the legacy menu that its choices are already in the option note. */
    spawn_args[n++] = "--spawn-switches";
    spawn_args[n++] = "recorded";
    host_set_args(n, spawn_args);
    /* Older recovery builds cache a four-pad port_config.h. Apply the
     * recorded switch to the host as well as the guest, retaining --pads. */
    if (spawn_retail) input_option("--pads", "4");
    else if (!host_arg("--pads"))
        input_option("--pads", !strcmp(host_arg("--extra-pads"), "on") ? "8" : "4");
    return 1;
}
#endif
