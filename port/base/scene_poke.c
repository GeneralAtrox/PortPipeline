/* A scripted run's two ways into the game's memory (scene_dump.c's options --poke-ram and --watch-ram):
 * --watch-ram A@V1:V2 (A hex: logs each write to guest word A, with the stack, in vertical blanks V1 to V2; the same
 * debug-register watch as --lockstep-watch, for a replay that has no lockstep: tools/lockstep.py names the stack),
 * --poke-ram A=V@V1:V2 (A hex, V a byte: writes V to guest address A on each frame of vertical blanks V1 to V2, a check's
 * way to a late scene, such as a stage the game would take a playthrough to reach; both sides of a compare pass it).
 * Nearest existing: scene_dump.c - these were in it; split out to keep both readable. */
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "console.h"
#include "scene_dump_doc.h"

static u32 g_watch_word, g_watch_from, g_watch_to, g_watch_on;
static u32 g_poke_addr, g_poke_value, g_poke_from, g_poke_to, g_poked;

int scene_poke_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--watch-ram")) {
        if (sscanf_s(value, "%x@%u:%u", &g_watch_word, &g_watch_from, &g_watch_to) != 3) exit(2);
    } else if (!strcmp(arg, "--poke-ram")) {
        if (sscanf_s(value, "%x=%u@%u:%u", &g_poke_addr, &g_poke_value, &g_poke_from, &g_poke_to) != 4 || g_poke_value > 0xffu)
            exit(2);
    } else return 0;
    return 2;
}

void scene_poke_poll(void)
{
    u32 v = port_vblank_count();
    if (g_poke_addr && v >= g_poke_from && v <= g_poke_to) {
        if (!console_poke(g_poke_addr, (u8)g_poke_value)) {
            port_log("scene: --poke-ram %x is not in the game's memory\n", g_poke_addr);
            g_poke_addr = 0;
        } else if (!g_poked++) {
            port_log("scene: --poke-ram %x=%u from vertical blank %u\n", g_poke_addr, g_poke_value, v);
        }
    }
    if (!g_watch_word) return;
    if (v >= g_watch_from && v <= g_watch_to) { /* re-armed each frame: the hit limit is per frame */
        console_watch(g_watch_word, v);
        g_watch_on = 1;
    } else if (g_watch_on && v > g_watch_to) {
        console_watch(0, v);
        g_watch_on = 0;
        g_watch_word = 0;
    }
}
