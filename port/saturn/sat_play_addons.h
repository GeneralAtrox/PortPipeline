/* Optional registry entries shared by games using the stock Saturn drive
 * settings. Include in one game hook translation unit. */
#ifndef SAT_PLAY_ADDONS_H
#define SAT_PLAY_ADDONS_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_cd.h"
#include "sat_display.h"
#include "sat_vdp.h"

static int sat_drive_start(void) { return sat_cd_fast_loads = 1; }
static const PortAddon sat_drive = {
    "saturn_drive", "Fast disc reads", "Fill the CD buffer without drive delays.",
    "Game", 1, 0, NULL, sat_drive_start
};

static void sat_play_defaults(void)
{
    sat_cd_fast_loads = 0;
}

/* Older settings precede command-line switches. Preserve that precedence
 * when forwarding either spelling to the shared registry. */
static int sat_play_alias(const PortAddon *entry, const char *value, int saved)
{
    char buf[64];
    if (!strcmp(value, "0")) value = "off";
    if (!strcmp(value, "1")) value = "on";
    if (saved) {
        snprintf(buf, sizeof buf, "--addon.%s", entry->name);
        port_addons_option(buf, value);
    } else {
        snprintf(buf, sizeof buf, "%s=%s", entry->name, value);
        port_addons_option("--addon", buf);
    }
    return 1;
}

static int sat_play_option(const char *arg, const char *value, int saved)
{
    if (!strcmp(arg, "--cd-fast-loads")) return sat_play_alias(&sat_drive, value, saved);
    return 0;
}
#endif
