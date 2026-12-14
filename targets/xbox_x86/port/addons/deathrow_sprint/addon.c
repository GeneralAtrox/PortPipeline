/* Deathrow European v2. The human movement branches query action 9 before
 * requesting sprint. Other readers of the same action include attacks and
 * disc control, so never synthesize a trigger in the pad packet. */
#include <string.h>
#include "xbp.h"
#include "xbp_hook.h"
#include "port_addon.h"

#define DR_SPRINT_OWNER 0x44525350u

static int sprint_requested(const XbCpu *cpu)
{
    if (cpu->ecx != 9) return 0;
    u32 ret = rd32(cpu->esp);
    if (ret != 0x113a20 && ret != 0x113bad && ret != 0x113e7b) return 0;

    /* EAX points at the binding map. Its back pointer identifies the
     * decoded pad for this player, including additional local seats. */
    u32 pad = cpu->eax - 0xc;
    if (!xbp_ram(pad, 0x1b4) || rd32(pad + 0x94) != pad) return 0;
    float x, y;
    u32 bits = rd32(pad + 0x1a0);
    memcpy(&x, &bits, sizeof x);
    bits = rd32(pad + 0x1b0);
    memcpy(&y, &bits, sizeof y);
    return x * x + y * y >= 0.8f * 0.8f;
}

static void sprint_action(XbCpu *cpu, u32 address, XbpOrigFn orig, void *ctx)
{
    (void)address;
    (void)ctx;
    int sprint = sprint_requested(cpu);
    orig(cpu);
    /* Preserve all guest side effects and the x87 stack depth. Only the
     * movement query's return value changes to 1.0 in extended precision. */
    if (sprint) cpu->st[cpu->ftop] = (XbF80){0x8000000000000000ull, 0x3fffu};
}

static int sprint_start(void)
{
    return !strcmp(xbp_disc_digest, MODULE_XBE) &&
           xbp_hook_add(DR_SPRINT_OWNER, 0x115920, NULL, NULL, sprint_action, NULL);
}

static void sprint_stop(void)
{
    xbp_hook_remove(DR_SPRINT_OWNER);
}

static const PortAddon deathrow_sprint = {
    "deathrow_sprint", "Automatic sprint", "Sprint at 80% stick travel without holding Attack Shift",
    "Game", 1, PORT_ADDON_LIVE, NULL, sprint_start, sprint_stop, NULL
};
