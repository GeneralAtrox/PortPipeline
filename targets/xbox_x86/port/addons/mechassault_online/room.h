#ifndef MA_ROOM_H
#define MA_ROOM_H
#include "netplay_ui.h"
#include "np_match.h"
#include <stdio.h>
#include "seed.h"

/* Online uses the shared Xbox lockstep adapter. No XOnline identity, tasks,
 * socket exports, Friends state or dashboard-resume records are installed. */
enum { MA_LOCAL, MA_ONLINE, MA_SETUP, MA_STAGING, MA_JOINING };
enum { MA_DES, MA_TDES, MA_LMS, MA_TLMS, MA_IT, MA_GRINDER, MA_STORY };
static const char *const ma_modes[] = {
    "Destruction", "Team Destruction", "Last Man Standing",
    "Team Last Man Standing", "Not It!", "Grinder", "Campaign"
};
static const char *const ma_tiers[] = {"Green", "Regular", "Veteran", "Elite"};
/* Verified against the level template names at +3C via 6BF10. */
static const char *const ma_mechs[] = {
    "Atlas", "Cougar", "Mad Cat", "Uziel", "Thor", "Ragnarok", "Belial", "Bowman",
    "Catapult", "Elemental", "Hackman", "Kit Fox", "Mad Dog", "Owens", "Prometheus",
    "Puma", "Summoner", "Timber Wolf", "Uller", "Vulture", "Ymir"
};
static const u32 ma_chassis[] = {
    0x6a95, 0x6a81, 0x6a8f, 0x6a7d, 0x6a8b, 0x6e2e, 0x6ccc, 0x6c9a,
    0x6a93, 0x7e33, 0x6d18, 0x6d04, 0x6cb4, 0x6a89, 0x6c43,
    0x6ce0, 0x6c8a, 0x6c6e, 0x6a85, 0x6a79, 0x7b92
};
enum { MA_CHASSIS_COUNT = sizeof ma_chassis / sizeof *ma_chassis };
_Static_assert(sizeof ma_mechs / sizeof *ma_mechs == MA_CHASSIS_COUNT, "chassis table");
static const char *const ma_skins[] = {"Red", "Blue", "Green", "Yellow"};
typedef struct MaSetup {
    u8 mode, players, bots, skill;
    u8 mech[4], skin[4];
} MaSetup;
static struct {
    MaSetup setup;
    int coop_owned;
    int page, cursor, count, active, match, local, launched;
    u32 previous[4], seats;
    HostPad pad;
    NpMatchRoom rooms[NP_MATCH_ROOMS];
    u8 digest[NET_DIGEST];
    char name[33], notice[80], joining[17];
    NpSession *room;
} ma_ui;

static int ma_team(void)
{
    return ma_ui.setup.mode == MA_TDES || ma_ui.setup.mode == MA_TLMS;
}

static void ma_limits(void)
{
    MaSetup *s = &ma_ui.setup;
    if (s->mode == MA_STORY) {
        s->bots = 0;
        if (s->players > 4) s->players = 4;
    }
    if (s->bots > 8 - s->players) s->bots = (u8)(8 - s->players);
    if (ma_team()) s->bots &= 0xfe;
}

static void ma_screen_set(int page)
{
    ma_ui.page = page;
    ma_ui.cursor = 0;
    ma_ui.notice[0] = 0;
    port_log("MechAssault: screen=%d seats=%x\n", page, ma_ui.seats);
}

static void ma_discard_room(void)
{
    np_match_close();
    if (ma_ui.room) {
        np_match_unlist();
        np_leave(ma_ui.room, 150);
        np_close(ma_ui.room, 0);
        ma_ui.room = NULL;
    }
}

static void ma_browse(void)
{
    if (xbp_net_active()) return;
    ma_ui.count = np_match_rooms("mechassault-coop", ma_ui.digest, 29730, NULL, NULL,
                                 ma_ui.rooms, NP_MATCH_ROOMS);
    if (ma_ui.cursor > ma_ui.count + 1) ma_ui.cursor = 0;
}

static int ma_open(const NpMatchRoom *target)
{
    if (xbp_net_active()) return !target;
    if (!np_live_available()) return 0;
    ma_ui.room = np_ui_start(target ? target->join : NULL, 29730, 3, 1);
    if (!ma_ui.room) return 0;
    np_mark_live(NULL);
    if (target) strcpy_s(ma_ui.joining, sizeof ma_ui.joining, target->id);
    np_match_close();
    return 1;
}

static void ma_adopt(void)
{
    np_match_unlist();
    np_mark_live(ma_ui.room);
    np_ui_adopt(ma_ui.room, 0);
    ma_ui.room = NULL;
    ma_ui.active = 0;
    ma_ui.launched = 1;
}

static void ma_service(void)
{
    NpSession *room = ma_ui.room;
    if (!room) return;
    np_service(room);
    char code[96], signal[96];
    int reach = np_join_code(room, code, sizeof code);
    ma_ui.seats = np_lobby_seats(room);
    if (ma_ui.page == MA_JOINING) {
        if (reach == 2 && ma_ui.joining[0]) np_match_guest(ma_ui.joining, code);
        int rc = np_join(room, 90000);
        if (rc == NP_GO) {
            u32 len;
            const u8 *p = np_setup(room, &len);
            if (p && (len == sizeof(MaSetup) || len == sizeof(MaSetup) + MA_SEED_BYTES)) {
                MaSetup s;
                memcpy(&s, p, sizeof s);
                int valid = 1;
                for (int i = 0; i < 4; ++i) valid &= s.mech[i] < MA_CHASSIS_COUNT && s.skin[i] < 4;
                if (valid && s.mode <= MA_STORY && s.skill < 4 && s.players >= 2 && s.players <= 4 &&
                    s.bots <= 8 - s.players) {
                    ma_has_seed = s.mode == MA_STORY && len == sizeof s + MA_SEED_BYTES;
                    if (ma_has_seed) memcpy(ma_seed, p + sizeof s, MA_SEED_BYTES);
                    ma_ui.setup = s;
                    ma_limits();
                    ma_adopt();
                    return;
                }
            }
        } else if (rc == NP_WAIT) return;
    } else if (!np_end(room)) {
        if (np_match_host("mechassault-coop", ma_ui.digest, ma_ui.name, (int)np_room_players(room),
                          ma_ui.setup.players, code, reach, signal, sizeof signal)) np_punch(room, signal);
        return;
    }
    ma_discard_room();
    ma_screen_set(MA_ONLINE);
    strcpy_s(ma_ui.notice, sizeof ma_ui.notice, "Room unavailable");
}

static int ma_wrap(int x, int step, int count)
{
    return (x + count + step) % count;
}

static void ma_options(int dir)
{
    MaSetup *s = &ma_ui.setup;
    switch (ma_ui.cursor) {
    case 0: s->mode = (u8)ma_wrap(s->mode, dir, MA_STORY + 1); break;
    case 1: s->players = (u8)(2 + ma_wrap(s->players - 2, dir, 3)); break;
    case 2: {
        int step = ma_team() ? 2 : 1;
        s->bots = (u8)(step * ma_wrap(s->bots / step, dir, (8 - s->players) / step + 1));
        break;
    }
    case 3: s->skill = (u8)ma_wrap(s->skill, dir, 4); break;
    }
    ma_limits();
}

/* Every tick of an established room reads the replicated pads. A local
 * overlay must never let one peer's unconfirmed input drive guest menus. */
static u32 ma_press(HostPad pad, unsigned seat)
{
    u32 held = pad.buttons;
    if (pad.y < -64) held |= HOST_PAD_UP;
    if (pad.y > 64) held |= HOST_PAD_DOWN;
    if (pad.x < -64) held |= HOST_PAD_LEFT;
    if (pad.x > 64) held |= HOST_PAD_RIGHT;
    u32 hit = held & ~ma_ui.previous[seat];
    ma_ui.previous[seat] = held;
    return hit;
}

static void ma_adjust_player(unsigned i, u32 hit)
{
    MaSetup *s = &ma_ui.setup;
    int d = !!(hit & HOST_PAD_RIGHT) - !!(hit & HOST_PAD_LEFT);
    int v = !!(hit & HOST_PAD_DOWN) - !!(hit & HOST_PAD_UP);
    s->mech[i] = (u8)ma_wrap(s->mech[i], d, MA_CHASSIS_COUNT);
    s->skin[i] = (u8)ma_wrap(s->skin[i], v, 4);
}

static void ma_navigate(u32 hit)
{
    MaSetup *s = &ma_ui.setup;
    int v = !!(hit & HOST_PAD_DOWN) - !!(hit & HOST_PAD_UP);
    int d = !!(hit & HOST_PAD_RIGHT) - !!(hit & HOST_PAD_LEFT);
    if (hit & HOST_PAD_B) {
        ma_discard_room();
        ma_screen_set(ma_ui.page == MA_ONLINE ? MA_LOCAL : ma_ui.page == MA_STAGING ? MA_SETUP : MA_ONLINE);
        ma_ui.local = 1;
        return;
    }
    if (ma_ui.page == MA_ONLINE) {
        ma_ui.cursor = ma_wrap(ma_ui.cursor, v, 2 + ma_ui.count);
        if (!(hit & HOST_PAD_A)) return;
        if (!ma_ui.cursor) {
            np_match_close();
            ma_screen_set(MA_SETUP);
        } else {
            const NpMatchRoom *r = ma_ui.cursor == 1 ? np_match_pick(ma_ui.rooms, ma_ui.count)
                                                     : &ma_ui.rooms[ma_ui.cursor - 2];
            if (r && ma_open(r)) ma_screen_set(MA_JOINING);
            else strcpy_s(ma_ui.notice, sizeof ma_ui.notice, "No open room available");
        }
    } else if (ma_ui.page == MA_SETUP) {
        ma_ui.cursor = ma_wrap(ma_ui.cursor, v, s->mode == MA_STORY ? 2 : 4);
        if (d) ma_options(d);
        if (hit & HOST_PAD_A) {
            if (ma_open(NULL)) ma_screen_set(MA_STAGING);
            else strcpy_s(ma_ui.notice, sizeof ma_ui.notice, "Could not open room");
        }
    } else if (ma_ui.page == MA_STAGING) {
        ma_adjust_player(0, hit);
        if (!(hit & HOST_PAD_A)) return;
        if ((ma_ui.seats & ~((1u << s->players) - 1)) || !(ma_ui.seats & 14u)) {
            strcpy_s(ma_ui.notice, sizeof ma_ui.notice, "Check player count before launch");
            return;
        }
        port_log("MechAssault: Launch %s players=%u AI=%u skill=%s teams=%u/%u\n",
                 ma_modes[s->mode], s->players, s->bots, ma_tiers[s->skill],
                 ma_team() ? s->bots / 2 : 0, ma_team() ? s->bots / 2 : 0);
        if (ma_ui.room) {
            u8 packet[sizeof *s + MA_SEED_BYTES];
            ma_has_seed = s->mode == MA_STORY && ma_read_seed();
            memcpy(packet, s, sizeof *s);
            if (ma_has_seed) memcpy(packet + sizeof *s, ma_seed, sizeof ma_seed);
            np_set_setup(ma_ui.room, packet, (u32)sizeof *s + (ma_has_seed ? MA_SEED_BYTES : 0));
            ma_adopt();
        } else ma_ui.launched = 1;
    }
}
#endif
