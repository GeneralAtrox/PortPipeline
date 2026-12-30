/* The followed animals in a state (gen_hook.h, GenWideKeep). The guest has deleted the object of a carried animal, so
 * nothing else in the state can bring it back. Nothing is written while no animal is followed.
 *
 * Little-endian, without pointers:
 *   header    animals, latched sprites (bytes), zone, tick
 *   animal    index (byte), slot (0: carried), flags (byte: edge + 1, 4 seen), screen x. Inside the screen that is all:
 *             the next list reads the rest from the object. Past an edge also
 *             x, y (32 bits), vx, vy, launch x, bounce, screen y, radius, flying, pose, delay (bytes) and three poses:
 *             dx, dy, tile, size (byte), patterns
 *   latched   its number in gen_wide.sat_extra (byte), patterns. They are the field's on screen: the next list may be
 *             finished already, with the animal in another pose or gone
 * Everything but the bytes and x, y is 16 bits. Patterns are as long as the size says.
 *
 * Nearest existing: gen_state.h - the shared blocks, which know no game. */
enum { ANIMAL_ART = ANIMAL_TILES*32, KEEP_SEEN = 4,
       KEEP_MAX = 6 + ANIMAL_LIMIT*(6 + 22 + 3*(7 + ANIMAL_ART) + 1 + ANIMAL_ART) };
typedef struct { const u8 *p, *end; int bad; } KeepIn;

/* Bytes of a sprite's patterns, 0 if no animal has that size. */
static u32 art_bytes(int size)
{
    int tiles = (1 + (size >> 2 & 3)) * (1 + (size & 3));
    return tiles <= ANIMAL_TILES ? tiles*32u : 0;
}

static u8 *put16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); return p + 2; }
static u8 *put32(u8 *p, u32 v) { return put16(put16(p, v), v >> 16); }
static u8 *put_art(u8 *p, const u8 *art, int size)
{
    memcpy(p, art, art_bytes(size));
    return p + art_bytes(size);
}

static const u8 *take(KeepIn *in, u32 n)
{
    static const u8 none[ANIMAL_ART] = {0};
    if (in->bad || (u32)(in->end - in->p) < n) { in->bad = 1; return none; }
    in->p += n;
    return in->p - n;
}
static int take8(KeepIn *in) { return *take(in, 1); }
static int take16(KeepIn *in) { const u8 *p = take(in, 2); return p[0] | p[1] << 8; }
static u32 take32(KeepIn *in) { u32 low = (u32)take16(in); return low | (u32)take16(in) << 16; }
static void take_art(KeepIn *in, u8 *art, int size)
{
    u32 n = art_bytes(size);
    if (!n) in->bad = 1;
    memcpy(art, take(in, n), n);
}

static u8 *put_animal(u8 *p, const Animal *a)
{
    int carried = a->slot == CARRY;
    p = put16(p, carried ? 0 : a->slot);
    *p++ = (u8)((a->edge + 1) | (a->seen ? KEEP_SEEN : 0));
    p = put16(p, a->screen_x);
    if (!a->edge) return p;
    p = put32(put32(p, a->x), a->y);
    p = put16(put16(put16(put16(p, a->vx), a->vy), a->launch_x), a->bounce);
    p = put16(p, carried ? a->screen_y : 0); /* not worked out before */
    *p++ = (u8)a->radius;
    *p++ = (u8)a->flying;
    *p++ = (u8)a->pose;
    *p++ = (u8)a->delay;
    for (int i = 0; i < 3; ++i) {
        const AnimalPose *pose = &a->poses[i];
        p = put16(put16(put16(p, pose->dx), pose->dy), pose->tile);
        *p++ = (u8)pose->size;
        p = put_art(p, pose->art, pose->size);
    }
    return p;
}

static void take_animal(KeepIn *in, Animal *a)
{
    int slot = take16(in), flags = take8(in);
    a->slot = slot ? slot : CARRY;
    a->edge = (flags & 3) - 1;
    a->seen = (flags & KEEP_SEEN) != 0;
    a->screen_x = (s16)take16(in);
    if (flags > 7 || a->edge > 1 || (slot ? slot < 0xb000 || slot > 0xffff-74 : !a->edge || a->seen)) in->bad = 1;
    if (!a->edge) return;
    a->x = take32(in);
    a->y = take32(in);
    a->vx = (s16)take16(in);
    a->vy = (s16)take16(in);
    a->launch_x = (s16)take16(in);
    a->bounce = (s16)take16(in);
    a->screen_y = (s16)take16(in);
    a->radius = take8(in);
    a->flying = take8(in);
    a->pose = take8(in);
    a->delay = take8(in);
    if (a->flying > 1 || a->pose > 2 || a->screen_y < -32 || a->screen_y >= 240) in->bad = 1;
    for (int i = 0; i < 3; ++i) {
        AnimalPose *pose = &a->poses[i];
        pose->dx = (s16)take16(in);
        pose->dy = (s16)take16(in);
        pose->tile = take16(in);
        pose->size = take8(in);
        if (pose->size > 15) in->bad = 1;
        take_art(in, pose->art, pose->size);
    }
}

static const u8 *save_animals(u32 *bytes)
{
    static u8 data[KEEP_MAX];
    u8 *p = data + 6;
    data[0] = data[1] = 0;
    put16(put16(data + 2, animal_zone), animal_tick);
    for (int i = 0; i < ANIMAL_LIMIT; ++i) {
        if (!animals[i].slot) continue;
        ++data[0];
        *p++ = (u8)i;
        p = put_animal(p, &animals[i]);
    }
    for (int n = 0; n < gen_wide.sat_extra_n; ++n) {
        if (!gen_extra_art[n]) continue;
        ++data[1];
        *p++ = (u8)n;
        p = put_art(p, gen_extra_art[n], gen_wide.sat_extra[n].flags >> 8 & 15);
    }
    *bytes = (u32)(p - data);
    return data[0] || data[1] ? data : NULL;
}

/* After clear_animals. A block that is wrong anywhere leaves everything cleared. */
static int load_animals(const u8 *data, u32 bytes)
{
    static Animal kept[ANIMAL_LIMIT];
    int latched[ANIMAL_LIMIT] = {0};
    KeepIn in = {data, data + bytes, 0};
    int count = take8(&in), sprites = take8(&in), zone = take16(&in), tick = take16(&in);
    memset(kept, 0, sizeof kept);
    if (count > ANIMAL_LIMIT || sprites > ANIMAL_LIMIT) return 0;
    for (int i = 0, last = -1; i < count && !in.bad; ++i) {
        int at = take8(&in);
        if (at <= last || at >= ANIMAL_LIMIT) return 0;
        take_animal(&in, &kept[last = at]);
    }
    for (int i = 0, last = -1; i < sprites && !in.bad; ++i) {
        int n = take8(&in);
        if (n <= last || n >= gen_wide.sat_extra_n) return 0;
        latched[i] = last = n;
        take_art(&in, latched_art[i], gen_wide.sat_extra[n].flags >> 8 & 15);
    }
    if (in.bad || in.p != in.end) return 0;
    memcpy(animals, kept, sizeof animals);
    animal_zone = zone;
    animal_tick = tick;
    for (int i = 0; i < sprites; ++i) gen_extra_art[latched[i]] = latched_art[i];
    return 1;
}

static const GenWideKeep animal_keep = {1, save_animals, load_animals};
