/* Retail 4D530017. Keep all persistent state in the level's own hierarchy,
 * player list and respawn queue. No host object addresses survive a restore. */
#include <string.h>
#include "xbp.h"
#include "xbp_hook.h"
#include "port_addon.h"

#define MA_COOP_OWNER 0x4d414350u
enum {
    MA_LEVEL_NAME = 0x3839f0, MA_SETTINGS = 0x387d68,
    MA_PLAYER = 0x387cec, MA_PLAYERS = 0x387cf4, MA_INPUT = 0x388eb4, MA_CAMERA = 0x524,
    MA_LOOKUP = 0xd2770, MA_CAMPAIGN_PAD_RETURN = 0x148cc,
    MA_DEATH = 0xccaa0, MA_DEATH_RETURN = 0xf3b3c,
    MA_RESPAWN_MASK = 0x3849e4, MA_RESPAWN_P2 = 0x387b00 + 20
};

typedef union MaFloat { u32 bits; float value; } MaFloat;

/* The guest dispatch consumes a normal x86 call frame. Restore the intercepted
 * function's complete CPU context, including its return value and x87 stack. */
static u32 ma_call(XbCpu *cpu, u32 fn, u32 self, const u32 *args, unsigned n)
{
    XbCpu saved = *cpu;
    cpu->ecx = self;
    u32 result = xbp_guest_call(cpu, fn, n, args);
    *cpu = saved;
    return result;
}

static u32 ma_pair(XbCpu *cpu, u32 fn, u32 self, u32 a, u32 b)
{
    return ma_call(cpu, fn, self, (u32[]){a, b}, 2);
}

static int ma_mission(void)
{
    const char *name = (const char *)xbp_ram(MA_LEVEL_NAME, 14);
    return name &&
           !_strnicmp(name, "Mission", 7) && name[7] >= '0' && name[7] <= '9' &&
           name[8] >= '0' && name[8] <= '9' && !_strnicmp(name + 9, ".wdf", 5);
}

static int ma_campaign(void)
{
    /* +84 is the multiplayer flag. Even an online room runs Campaign. */
    u32 settings = rd32(MA_SETTINGS);
    return settings && !rd8(settings + 0x84) && ma_mission();
}

/* As in 1B2CC0, create fresh objects and allocate their own level IDs.
 * Append the player so all scripted slot-zero lookups still resolve P1. */
static u32 ma_object(XbCpu *cpu, u32 root, u32 parent, u32 token)
{
    u32 obj = ma_pair(cpu, 0x6c790, root, rd32(token), 0);
    if (!obj) return 0;
    u32 id = ma_call(cpu, 0x6c030, root, NULL, 0);
    ma_call(cpu, 0x6d550, obj, &id, 1);
    ma_pair(cpu, 0x70bc0, obj, parent, 1);
    ma_call(cpu, 0x6c750, root, &obj, 1);
    return obj;
}

static void ma_spawn(XbCpu *cpu, u32 root, u32 first)
{
    if (!root || !first || !ma_campaign() || rd32(first + 0x68) != root ||
        !rd32(first + 8) || ma_pair(cpu, MA_LOOKUP, 0, 1, root)) return;
    /* ESI is the one-based CampaignPortNumber used by 148D3. Never bind
     * both mechs to the same handle or open a vacant network seat. */
    if (cpu->esi != 1 || !(xbp_pad_mask() & 2u)) {
        port_log("Campaign co-op: need Campaign on port 1 and a second connected seat\n");
        return;
    }

    u32 type = rd32(rd32(MA_SETTINGS) + 0xa8);
    u32 original = ma_call(cpu, 0xd2880, first, NULL, 0);
    u32 position = original ? rd32(original + 0xa4) : 0;
    if (!type || type == ~0u || !position) return;

    u32 game = ma_call(cpu, 0xcb000, 0, NULL, 0);
    u32 player = ma_object(cpu, root, rd32(first + 8), MA_PLAYER);
    if (!player) return;
    wr32(player + 0x90, rd32(first + 0x90)); /* same faction */
    wr32(player + 0xa8, 1);
    wr8(player + 0xb4, 2);
    wr32(player + 0xb8, 1);
    wr8(player + 0xc2, 1); /* local camera, included in D2EC0 and DCEB0 */
    wr8(player + 0xc3, 1);
    wr32(player + 0xcc, 1); /* XInput port */
    wr32(player + 0x194, type);

    u32 camera = ma_call(cpu, 0xcb450, game, (u32[]){root, MA_CAMERA, 0, 0, 0}, 5);
    if (!camera) goto cancel;
    ma_pair(cpu, 0x70bc0, camera, player, 1);
    wr8(camera + 0xb9, 1);
    if (!ma_object(cpu, root, player, MA_INPUT)) goto cancel;

    u32 mech = ma_call(cpu, 0xcb450, game, (u32[]){root, type, 1, 1, 0}, 5);
    if (!mech) goto cancel;
    ma_pair(cpu, 0x70bc0, mech, player, 1);
    u32 target = rd32(mech + 0xa4);
    if (!target) goto cancel;
    wr32(mech + 0x90, rd32(first + 0x90));

    /* Separate the two start transforms before 142A0 replaces the level
     * placeholders, grounds each chassis and associates each camera and HUD.
     * Copy only the position and heading read by E7700/E7760. */
    MaFloat x = {rd32(position)};
    x.value += 16.0f;
    wr32(target, x.bits);
    wr32(target + 4, rd32(position + 4));
    wr32(target + 8, rd32(position + 8));
    wr32(target + 0x28, rd32(position + 0x28));
    ma_call(cpu, 0xe8570, mech, NULL, 0);
    /* 13940 consults the loadout for each slot. The first unlocked mech
     * in a later level can differ from the chassis loaded for P1. */
    ma_pair(cpu, 0xe57c0, rd32(MA_SETTINGS) + 0xa8, 1, type);
    port_log("Campaign co-op: %.13s P1=%08x P2=%08x chassis=%x\n",
             (const char *)xbp_ram(MA_LEVEL_NAME, 14), first, player, type);
    return;

cancel:
    ma_call(cpu, 0x6c840, root, &player, 1);
    port_log("Campaign co-op: could not construct player two\n");
}

/* F4B90 selects a model using the level's variant string. Mission 2
 * ships cougar_rain.node instead of cougar.node. Copy P1's variant via
 * the game's string assignment before the model loads, including on
 * respawn. The game still creates an independent instance for P2. */
static void ma_variant(XbCpu *cpu, u32 address, void *context)
{
    (void)address;
    (void)context;
    u32 mech = cpu->ecx, player = rd32(mech + 8), root = rd32(mech + 0x68);
    if (!player || !root || !ma_campaign() || ma_pair(cpu, MA_LOOKUP, 0, 1, root) != player) return;
    u32 first = ma_pair(cpu, MA_LOOKUP, 0, 0, root);
    u32 other = first ? ma_call(cpu, 0xd2880, first, NULL, 0) : 0;
    if (!other || other == mech) return;
    u32 begin = rd32(other + 0x9ac), end = rd32(other + 0x9b0);
    if (begin && end > begin && xbp_ram(begin, end - begin))
        ma_pair(cpu, 0x13f90, mech + 0x9ac, begin, end);
}

static void ma_lookup(XbCpu *cpu, u32 address, XbpOrigFn orig, void *context)
{
    (void)address;
    (void)context;
    int setup = rd32(cpu->esp) == MA_CAMPAIGN_PAD_RETURN && !rd32(cpu->esp + 4);
    u32 root = setup ? rd32(cpu->esp + 8) : 0;
    orig(cpu);
    if (setup) ma_spawn(cpu, root, cpu->eax);
}

/* The stock campaign death path consumes a life or fails the mission.
 * Only P1 may do that. For P2 use the engine's per-player spot respawn
 * (CE930 case 1). Let the normal death animation finish before queuing. */
static void ma_death(XbCpu *cpu, u32 address, XbpOrigFn orig, void *context)
{
    (void)address;
    (void)context;
    if (rd32(cpu->esp) == MA_DEATH_RETURN && rd32(cpu->esp + 4) == 1 && ma_campaign() &&
        cpu->edi && rd32(cpu->edi + 0xcc) == 1 && rd32(cpu->edi + 0x194) &&
        ma_pair(cpu, MA_LOOKUP, 0, 1, 0) == cpu->edi) {
        u32 body = rd32(cpu->esi + 0xa0);
        if (body && rd32(cpu->esi + 8) == cpu->edi) {
            wr32(MA_RESPAWN_P2, 1);
            for (u32 i = 0; i < 12; i += 4) wr32(MA_RESPAWN_P2 + 4 + i, rd32(body + 0x48 + i));
            wr32(MA_RESPAWN_P2 + 16, rd32(body + 0x74));
            wr32(MA_RESPAWN_MASK, rd32(MA_RESPAWN_MASK) | 2u);
            cpu->esp += 4; /* cdecl, caller pops the two arguments */
            port_log("Campaign co-op: P2 spot respawn queued\n");
            return;
        }
    }
    orig(cpu);
}

/* A lethal hit can leave a campaign chassis wrecked without the explosion
 * event that normally arms F3990's timer. Preserve its delay and let P1's
 * timer dispatch through the original life and defeat policy. */
static void ma_damage(XbCpu *cpu, u32 address, XbpOrigFn orig, void *context)
{
    u32 mech = cpu->ecx;
    (void)address;
    (void)context;
    orig(cpu);
    if (rd32(mech + 0x88) || rd8(mech + 0x8ec) || !ma_campaign()) return;
    u32 list = rd32(MA_PLAYERS);
    if (!list || rd32(MA_PLAYERS + 4) != list + 8) return;
    u32 second = rd32(list + 4), parent = rd32(mech + 8);
    if (!second || rd32(second + 0xcc) != 1 || (parent != rd32(list) && parent != second)) return;

    double now;
    memcpy(&now, xbp_ram(0x364610, sizeof now), sizeof now);
    MaFloat delay = {rd32(mech + 0x8e4)};
    delay.value = (float)(now + delay.value);
    wr32(mech + 0x8e8, delay.bits);
    wr8(mech + 0x8ec, 1);
}

/* After a result the title saves the profile, shuts down the renderer,
 * and passes the next command to default.xbe in the Xbox launch page. */
static void ma_launch(XbCpu *cpu, u32 address, XbpOrigFn orig, void *context)
{
    (void)address;
    (void)context;
    int from_title = rd32(cpu->esp) == 0x239183 && ma_mission();
    orig(cpu);
    if (!from_title || cpu->eax) return;
    u32 slot = rd32(0x2e7d9c), page = rd32(slot);
    if (!page || rd32(page + 4) != 0x4d530017) return;
    static const char image[] = "\\Device\\CdRom0;default.xbe";
    const char *path = (const char *)xbp_ram(page + 8, sizeof image);
    if (path && !_strnicmp(path, image, sizeof image)) xbp_relaunch(slot);
}

#include "../mechassault_online/view.h"

static void ma_coop_stop(void)
{
    xbp_hook_remove(MA_COOP_OWNER);
    ma_view_release();
}

static int ma_coop_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE)) return 0;
    if (!ma_view_install()) return 0;
    if (xbp_hook_add(MA_COOP_OWNER, MA_LOOKUP, NULL, NULL, ma_lookup, NULL) &&
        xbp_hook_add(MA_COOP_OWNER, 0xf0960, NULL, NULL, ma_damage, NULL) &&
        xbp_hook_add(MA_COOP_OWNER, MA_DEATH, NULL, NULL, ma_death, NULL) &&
        xbp_hook_add(MA_COOP_OWNER, 0xf4f10, ma_variant, NULL, NULL, NULL) &&
        xbp_hook_add(MA_COOP_OWNER, 0x164aa, NULL, NULL, ma_launch, NULL) &&
        xbp_relaunch_enable()) return 1;
    ma_coop_stop();
    return 0;
}

static const PortAddon mechassault_coop_campaign = {
    "mechassault_coop_campaign", "2-Player Co-op Campaign",
    "Connect two local pads or join a two-seat room before the mission. P1 owns progress and defeat.",
    "Game", 0, PORT_ADDON_NETPLAY, NULL, ma_coop_start, ma_coop_stop, NULL, NULL
};
