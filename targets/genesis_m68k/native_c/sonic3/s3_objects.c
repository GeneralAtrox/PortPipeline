/* A pass of all objects at a higher rate. The two players run in every pass and move by shares of their speeds. All the
 * other objects run in the pass that ends a frame of the console, whole, as they do on it: their logic is the
 * cartridge's, and it counts frames. From there on each one that its speed moves goes on along that speed, and what
 * hangs on a player goes on with the player, until its next frame puts it back where its own logic left it.
 *
 * Nearest existing: execute_objects.c - the console's one pass a frame. */
#include "s3_piece.h"

#define OBJECTS 0xFFFFB000u
#define PLAYER_ROUTINE 0xFFFFB005u
#define SPRITE_LISTS 0xFFFFAC00u
#define OBJECTS_ARE_FROZEN 0xFFFFF623u
#define HUMAN_FRAMES 0xFFFFF702u
#define LOCKS_CONTROLS 0xFFFFF7CAu
#define LOCKS_PARTNER 0xFFFFF7CBu
#define TWO_PLAYERS 0xFFFFFFD8u
#define slot_at(number) (OBJECTS + (number) * S3_SLOT_SIZE)
#define its_long(at, offset) gen_load((at) + (offset), 4)

enum { OBJ_SONIC = 0x011BB8, OBJ_TAILS = 0x0143B2, DRAW_SPRITE = 0x019240, RUN_SITE = 0x0191C6, DRAW_SITE = 0x0191E8 };
enum { RENDER_FLAGS = 4, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, STATUS = 0x2A };
enum { WAS_ON_SCREEN = 0x80, HAS_PARTS = 0x40, IS_TOUCHED = 0x78, DYING = 6, DROWNING = 12, NEAR = 8 };
enum { PLAYERS = 2, PLAYER_SLOTS = 4, DRAWN_SLOTS = 94, FIRST_EFFECT = 94 };
enum { LISTS = 8, LIST_WORDS = 64, LIST_BYTES = 128, LIST_END = 0x7E };

int s3_pass, s3_shares;

static const u32 pads[PLAYERS] = {0xFFFFF605u, 0xFFFFF607u}; /* the buttons that went down, on each pad */
static const u32 presses[PLAYERS] = {0xFFFFF603u, 0xFFFFF66Bu}; /* and as Sonic and Tails see them */

static u32 is_player(u32 number)
{
    u32 routine = its_long(slot_at(number), 0u);
    return number < PLAYERS && (routine == OBJ_SONIC || routine == OBJ_TAILS);
}

/* Every object back to where its own logic left it, and as far on as something else has moved it since */
static void put_back(void)
{
    for (u32 i = 0; i < S3_SLOTS; ++i) {
        u32 at = slot_at(i);
        if (!S3->ahead[i]) continue;
        S3->ahead[i] = 0;
        gen_store(at + X_POSITION, 4, S3->at[i][0] + its_long(at, X_POSITION) - S3->shown[i][0]);
        gen_store(at + Y_POSITION, 4, S3->at[i][1] + its_long(at, Y_POSITION) - S3->shown[i][1]);
    }
}

static void go_ahead(u32 number, u32 x, u32 y)
{
    u32 at = slot_at(number);
    S3->ahead[number] = 1;
    S3->at[number][0] = its_long(at, X_POSITION);
    S3->at[number][1] = its_long(at, Y_POSITION);
    S3->shown[number][0] = S3->at[number][0] + x;
    S3->shown[number][1] = S3->at[number][1] + y;
    gen_store(at + X_POSITION, 4, S3->shown[number][0]);
    gen_store(at + Y_POSITION, 4, S3->shown[number][1]);
}

/* A speed's way since the last frame's end */
static u32 way(u32 speed, s32 gone) { return (u32)((s64)(s16)speed * 256 * gone / (s32)gen_sim_hz()); }

static void send_ahead(void)
{
    s32 gone = (s32)(S3->phase + gen_native_hz());
    if (is_tick()) gone -= (s32)gen_sim_hz();
    for (u32 i = 0; i < S3_SLOTS; ++i) {
        u32 at = slot_at(i), how = S3->moves[i];
        if (how == S3_STILL || is_player(i) || !its_long(at, 0u)) continue;
        if (how >= S3_BY_PLAYER) {
            u32 player = how - S3_BY_PLAYER, from = slot_at(player);
            u32 x = gen_load(from + X_POSITION, 2) - S3->player[player][0], y = gen_load(from + Y_POSITION, 2) - S3->player[player][1];
            if (x | y) go_ahead(i, x << 16, y << 16);
        } else if (gone && !(gen_load(at + RENDER_FLAGS, 1) & HAS_PARTS) && !(gen_load(at + STATUS, 1) & IS_TOUCHED))
            go_ahead(i, way(gen_load(at + X_SPEED, 2), gone), way(gen_load(at + Y_SPEED, 2), gone));
    }
}

/* A shield, stars, dust or Tails' tails stand exactly where their player does. */
static void note_followers(void)
{
    for (u32 p = 0; p < PLAYERS; ++p) {
        S3->player[p][0] = (u16)gen_load(slot_at(p) + X_POSITION, 2);
        S3->player[p][1] = (u16)gen_load(slot_at(p) + Y_POSITION, 2);
    }
    for (u32 i = FIRST_EFFECT; i < S3_SLOTS; ++i)
        for (u32 p = 0; p < PLAYERS; ++p) {
            u32 y = gen_load(slot_at(i) + Y_POSITION, 2) - S3->player[p][1];
            if (gen_load(slot_at(i) + X_POSITION, 2) == S3->player[p][0] && (u16)(y + NEAR) <= 2 * NEAR && is_player(p)) {
                S3->moves[i] = (u8)(S3_BY_PLAYER + p);
                break;
            }
        }
}

static void run_slot(u32 number)
{
    m68k.a[0] = slot_at(number);
    m68k.d[0] = test(4, mine(0u, 4));
    if (!m68k.d[0]) return;
    m68k.a[1] = m68k.d[0];
    call(RUN_SITE, m68k.a[1]);
}

static void draw_slots(u32 first, u32 end)
{
    for (u32 i = first; i < end; ++i) {
        m68k.a[0] = slot_at(i);
        if (mine(0u, 4) && mine(RENDER_FLAGS, 1) & WAS_ON_SCREEN) call(DRAW_SITE, DRAW_SPRITE);
    }
}

static void keep_sprites(void)
{
    for (u32 i = 0; i < LISTS * LIST_WORDS; ++i) S3->sprites[i] = (u16)gen_load(SPRITE_LISTS + 2u * i, 2);
}

/* The last frame's objects are drawn again behind the players, who have drawn themselves. */
static void draw_kept_sprites(void)
{
    for (u32 list = 0; list < LISTS; ++list) {
        const u16 *kept = S3->sprites + list * LIST_WORDS;
        u32 at = SPRITE_LISTS + list * LIST_BYTES, bytes = gen_load(at, 2);
        for (u32 i = 1; i <= kept[0] / 2u && i < LIST_WORDS && bytes < LIST_END; ++i) {
            if ((kept[i] == (slot_at(0u) & 0xFFFFu) && is_player(0u)) || (kept[i] == (slot_at(1u) & 0xFFFFu) && is_player(1u))) continue;
            bytes += 2u;
            gen_store(at + bytes, 2, kept[i]);
        }
        gen_store(at, 2, bytes);
    }
}

/* What goes down counts in the pass that ends a frame, as the console would see it: a jump begins and ends where it does
 * there. Until then the passes gather it. Gives the pads' own bytes, for show_pads(). */
static void gather_pads(u8 own[PLAYERS])
{
    for (u32 i = 0; i < PLAYERS; ++i) {
        own[i] = (u8)gen_load(pads[i], 1);
        S3->pressed[i] |= own[i];
        gen_store(pads[i], 1, is_tick() ? S3->pressed[i] : 0u);
    }
}

static void show_pads(const u8 own[PLAYERS])
{
    for (u32 i = 0; i < PLAYERS; ++i) {
        gen_store(pads[i], 1, own[i]);
        if (is_tick()) S3->pressed[i] = 0;
    }
}

/* Buttons that something else than a pad presses for a player stay in memory for a frame. */
static u32 is_pressed_for(u32 player)
{
    if (player == 0u) return gen_load(LOCKS_CONTROLS, 1);
    return gen_load(LOCKS_PARTNER, 1) || !gen_load(HUMAN_FRAMES, 2);
}

static void run_players(void)
{
    if (!S3->primed) { /* the first frame sets them up: one whole step, before any object can take hold of them */
        if (!is_tick()) return;
        s3_shares = 0;
    }
    for (u32 i = 0; i < PLAYERS; ++i) {
        u32 at = presses[i], hidden = is_tick() ? 0u : gen_load(at, 1);
        if (!is_player(i)) continue;
        if (hidden) gen_store(at, 1, 0u);
        run_slot(i);
        if (hidden && is_pressed_for(i)) gen_store(at, 1, gen_load(at, 1) | hidden);
    }
    s3_shares = 1;
    S3->past_x[S3->past++ & (S3_PAST - 1)] = (u16)gen_load(OBJECTS + X_POSITION, 2);
}

/* One frame of all the others */
static void run_others(u32 is_running)
{
    for (u32 i = 0; i < S3_SLOTS; ++i) S3->moves[i] = S3_STILL;
    s3_shares = 0;
    for (u32 i = 0; i < S3_SLOTS; ++i) {
        if (is_player(i)) continue;
        m68k.d[7] = S3_SLOTS - 1u - i;
        if (is_running || i < PLAYER_SLOTS || i >= DRAWN_SLOTS) run_slot(i);
        else draw_slots(i, i + 1u);
    }
    s3_shares = 1;
}

void s3_run_objects(void)
{
    u32 routine = gen_load(PLAYER_ROUTINE, 1), is_running = gen_load(TWO_PLAYERS, 2) || routine == DROWNING || routine < DYING;
    u8 own[PLAYERS];
    put_back();
    gather_pads(own);
    if (!gen_load(OBJECTS_ARE_FROZEN, 1)) {
        run_players();
        if (is_tick()) {
            run_others(is_running);
            note_followers();
        }
        send_ahead();
        if (!is_tick() && S3->primed) draw_kept_sprites();
        else if (!is_tick()) draw_slots(0u, S3_SLOTS);
    }
    show_pads(own);
    if (!is_tick()) return;
    keep_sprites();
    S3->primed = 1;
}
