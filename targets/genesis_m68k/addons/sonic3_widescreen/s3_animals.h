/* Obj_Animal ($2bd98). Follow only badnik rescues, never the scripted
   animals or delayed releases from a capsule. A slot is a source until
   deletion. Afterwards it is free for the guest to reuse immediately. */
enum { ANIMAL_PC = 0x2bd98, ANIMAL_TILES = 6, ANIMAL_LIMIT = 16, CARRY = -1 };
typedef struct {
    int dx, dy, size, tile;
    u8 art[ANIMAL_TILES*32];
} AnimalPose;

typedef struct {
    int slot; /* zero if free, positive guest address, or CARRY after deletion */
    int seen, edge, screen_x, screen_y;
    u32 x, y; /* 16.16 world coordinates, 8.8 velocities */
    int vx, vy, launch_x, bounce, radius, flying, pose, delay;
    AnimalPose poses[3];
} Animal;

static Animal animals[ANIMAL_LIMIT];
static int animal_zone, animal_tick;
static u8 latched_art[ANIMAL_LIMIT][ANIMAL_TILES*32]; /* what gen_extra_art points to */

static void clear_animals(void)
{
    memset(animals, 0, sizeof animals);
    for (int i = 0; i < 48; ++i) gen_extra_art[i] = NULL;
}

/* FindFloor ($105da). Test the same top-solid bit, collision path,
   reflected height profile and adjacent block for a full or inverted tile. */
static int floor_height(int plane, int x, int y)
{
    int block = layout_block(plane, x, y);
    if (block < 0 || !(block & 0x1000) || !(block & 1023)) return 0;
    u32 table = r32(0xf796) & 0xffffff;
    int index = cart16(table + 2*(block & 1023));
    if (!index || index >= 512) return 0;
    int col = (block & 0x400 ? ~x : x) & 15;
    int height = (s8)rom[0x706a0 + 16*index + col];
    return block & 0x800 ? -height : height;
}

static int floor_distance(int plane, int x, int y)
{
    int h = floor_height(plane, x, y);
    if (h > 0 && h != 16) return 15 - (y & 15) - h;
    if (!h || (h < 0 && h + (y & 15) >= 0)) return 0;
    /* Only negative distances cause an animal to bounce. */
    h = floor_height(plane, x, y-16);
    if (h < 0) h = h + (y & 15) < 0 ? 16 : 0;
    return -1 - (y & 15) - h;
}

static void move_animal(Animal *a)
{
    int release = a->pose == 2; /* initial straight-up release */
    a->x += a->vx * 256;
    a->y += a->vy * 256;
    a->vy += release || !a->flying ? 0x38 : 0x18;
    if (!release && !a->flying) a->pose = a->vy < 0;
    if (a->vy >= 0) {
        int x = a->x >> 16, y = (a->y >> 16) + a->radius;
        int dy = floor_distance(0, x, y);
        if (ram[0xf664]) {
            int other = floor_distance(1, x - (s16)r16(0xee3e), y - (s16)r16(0xee40));
            if (other < dy) dy = other;
        }
        if (dy < 0) {
            a->y += dy * 65536;
            a->vy = a->bounce;
            if (release) {
                a->vx = a->launch_x;
                a->pose = 1;
            }
        }
    }
    if (!release && a->flying && --a->delay < 0) {
        a->delay = 1;
        a->pose ^= 1;
    }
}

/* The five retail mappings all have a single 16x16, 24x16 or 16x24
   piece per pose. Snapshot both animation frames before the slot clears. */
static int snapshot_animal(Animal *a, int slot)
{
    u32 map = r32(slot+12) & 0xffffff;
    int flip = ram[slot+4] & 3;
    for (int i = 0; i < 3; ++i) {
        u32 p = map + (s16)cart16(map + 2*i);
        if (p > 0x1ffff8 || cart16(p) != 1) return 0;
        AnimalPose *pose = &a->poses[i];
        pose->size = rom[p+3] & 15;
        int w = 1 + (pose->size >> 2), h = 1 + (pose->size & 3);
        if (w*h > ANIMAL_TILES) return 0;
        pose->dx = (s16)cart16(p+6);
        pose->dy = (s8)rom[p+2];
        if (flip & 1) pose->dx = -pose->dx - w*8;
        if (flip & 2) pose->dy = -pose->dy - h*8;
        pose->tile = (r16(slot+10) + cart16(p+4)) ^ (flip << 11);
        for (int j = 0; j < w*h; ++j)
            memcpy(pose->art + 32*j, vram + 32*((pose->tile+j)&2047), 32);
    }
    return 1;
}

static void observe_animal(int slot)
{
    if (slot < 0xb000 || slot > 0xffff-74) return;
    if (ram[slot+44] || ram[slot+56] || ram[slot+48] >= 12 || ram[slot+34] > 2) return;
    Animal *a = NULL;
    for (int i = 0; i < ANIMAL_LIMIT; ++i) {
        if (animals[i].slot == slot) { a = &animals[i]; break; }
        if (!animals[i].slot) a = &animals[i];
    }
    if (!a) return;
    int x = (s16)(r16(slot+16) - r16(0xee80));
    int radius = ram[slot+7];
    int edge = x < -radius ? -1 : x >= 320+radius ? 1 : 0;
    /* Camera motion can carry even the vertical release across either edge. */
    int outward = a->slot && !a->edge && edge*(x - a->screen_x) > 0;
    a->slot = slot;
    a->seen = 1;
    a->screen_x = x;
    a->edge = edge;
    a->x = r32(slot+16);
    a->y = r32(slot+20);
    a->vx = (s16)r16(slot+24);
    a->vy = (s16)r16(slot+26);
    a->pose = ram[slot+34];
    a->delay = ram[slot+36];
    if (!edge) return;
    if (!outward || !snapshot_animal(a, slot)) { a->slot = 0; return; }
    a->radius = ram[slot+30];
    a->launch_x = (s16)r16(slot+50);
    a->bounce = (s16)r16(slot+52);
    /* Dispatch table selects $2c086 (flight) or $2c046 (hop). */
    a->flying = cart16(0x2bdaa + 2*ram[slot+48]) == 0x2e0;
}

/* Advance once per gameplay update when the next SAT is complete, even
   when the host skips presentation. Keep the latched scanout independent. */
static void finish_animals(void)
{
    int tick = r16(0xfe04);
    int advance = tick != animal_tick;
    animal_tick = tick;
    for (int i = 0; i < ANIMAL_LIMIT; ++i) {
        Animal *a = &animals[i];
        if (!a->slot) continue;
        if (a->seen) { a->seen = 0; continue; }
        if (a->slot > 0) {
            if (!a->edge || r32(a->slot) == ANIMAL_PC) { a->slot = 0; continue; }
            a->slot = CARRY;
        }
        if (advance) move_animal(a);
        int x = (s16)((a->x >> 16) - r16(0xee80));
        int y = (((int)(a->y >> 16) - r16(0xee84) + 128) & r16(0xeeaa)) - 128;
        a->screen_x = x;
        a->screen_y = y;
        AnimalPose *p = &a->poses[a->pose];
        int left = x + gen_pending.shift_a + p->dx;
        int right = left + 8*(1+(p->size >> 2));
        int returned = a->edge < 0 ? left >= gen_pending.shift_a : right <= gen_pending.shift_a+320;
        if (left >= gen_pending.width || right <= 0 || y >= 240 || y < -32 || returned)
            a->slot = 0;
    }
}

static void publish_animals(void)
{
    if (!gen_wide.width || gen_view.closing || gen_view.cover || animal_zone != r16(0xfe10)) {
        clear_animals();
        return;
    }
    for (int i = 0; i < 48; ++i) gen_extra_art[i] = NULL;
    for (int i = 0; i < ANIMAL_LIMIT; ++i) {
        Animal *a = &animals[i];
        if (a->slot != CARRY || gen_wide.sat_extra_n >= 48) continue;
        AnimalPose *p = &a->poses[a->pose];
        int n = gen_wide.sat_extra_n++;
        gen_wide.sat_extra[n] = (GenWideSprite){
            (s16)(a->screen_x + gen_wide.shift_a + p->dx), (u16)(a->screen_y + 128 + p->dy),
            (u16)(p->size << 8), (u16)p->tile};
        memcpy(latched_art[i], p->art, sizeof latched_art[i]);
        gen_extra_art[n] = latched_art[i];
    }
}

#include "s3_animal_state.h"
