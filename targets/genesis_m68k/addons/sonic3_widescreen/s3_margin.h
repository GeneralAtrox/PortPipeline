/* Read the level layout directly for margin pixels. The VDP name table
   wraps every 512 dots and belongs exclusively to the guest. */
static int stream_bg;
static u32 strip_table;

static int layout_block(int plane, int x, int y)
{
    int row = r16(0x8008 + 2*plane + ((y >> 5) & r16(0xeeae)));
    if (x < 0 || row < 0x8000 || row + (x >> 7) >= 0x9000) return -1;
    int chunk = ram[row + (x >> 7)];
    return r16(chunk*128 + (y & 112) + ((x >> 3) & 14));
}

static u32 side_tile(int plane, int x, int y, u32 original)
{
    int span = r16(0x8000 + plane*2)*128;
    /* AIZ1_BGDrawArray repeats the first $220 lines in-place.
       Only the lower band actually scrolls through layout chunks. */
    if (plane && !gen_view.stream) {
        if (r16(0xfe10) || r16(0xeec2) >= 12) return original;
        if (r16(0xeec2) == 8 && y < 0x220) return original;
    }
    if (x < 0 || x >= span) return original;
    if (!plane && gen_view.strips) {
        /* Moving launch towers have independent vertical scroll. */
        int limit = 0;
        for (int i = 0; i < 64; ++i) {
            limit += cart16(gen_view.strips + 2*i);
            if (x < limit) {
                y += (s16)r16(0xa900 + 4*i) - (s16)r16(0xee84);
                break;
            }
        }
    }
    int attr = layout_block(plane, x, y);
    if (attr < 0) return original;
    int flip = (attr >> 10) & 3;
    int piece = ((y & 8) >> 2) | ((x >> 3) & 1);
    return r16(0x9000 + (attr & 1023)*8 + (piece ^ flip)*2) ^ (flip << 11);
}

static void prepare_field(const u8 *vsram)
{
    /* Water distortion reaches above the playfield's lower edge even
       behind opaque cave walls. Stabilise the shallow fringe while
       preserving deeper water, other zones and the guest's scroll table. */
    int depth = r16(0xf646) - (vsram[0]*256 + vsram[1]);
    int aiz = !r16(0xfe10);
    int routine = r16(0xeec2);
    gen_view.still = aiz && routine == 8 && ram[0xf730] &&
                     depth >= 208 && depth < 224 ? (u16)depth : 0;

    /* Equal horizontal limits fence in the boss arena. AIZ1 also pins
       the camera inside the hollow tree just before the approach. */
    int left = r16(0xee14);
    int arena = left == r16(0xee16) && !(aiz && left == 0x2c60);
    /* Keep a single wipe across the fire map swap and the act handoff.
       Change direction only after four consecutive fields of agreement. */
    int close = arena || (aiz && routine >= 12) ||
                (r16(0xfe10) == 1 && routine <= 4 && gen_view.cover);
    if (close != gen_view.closing) {
        if (++gen_view.wait >= 4) {
            gen_view.closing = (u8)close;
            gen_view.wait = 0;
        }
    } else gen_view.wait = 0;
    if (gen_view.closing) {
        if (gen_view.cover < 24) ++gen_view.cover;
    } else if (gen_view.cover) --gen_view.cover;
}

static void extra(int left, int y, int flags, int tile)
{
    GenWideState *w = &gen_pending;
    if (left >= w->width || left + 8*(1+((flags >> 10)&3)) <= 0 ||
        w->sat_extra_n >= 48) return;
    for (unsigned i = 0; i < w->sat_extra_n; ++i) {
        GenWideSprite *s = &w->sat_extra[i];
        if (s->left == left && s->y == y && s->tile == tile) return;
    }
    w->sat_extra[w->sat_extra_n++] =
        (GenWideSprite){(s16)left, (u16)y, (u16)flags, (u16)tile};
}

/* Only visit records beside the manager's active interval. The status
   cursor walks two bytes per four-byte ROM record, in either direction. */
static void rings(int step)
{
    int view = (s16)r16(0xee80) - gen_pending.shift_a;
    int begin = (int)r32(0xee42), end = (int)r32(0xee46);
    if (begin < 4 || end < begin || end >= 0x200000) return;
    int at = step < 0 ? begin - 4 : end;
    int status = r16(0xee4a) + (at - begin)/2;
    while (at >= 0 && at <= 0x1ffffc && status >= 0xe700 && status < 0xeb00) {
        int x = cart16(at) - view;
        if (x < -8 || x >= gen_pending.width + 8) break;
        int y = (cart16(at+2) - r16(0xee84) + 8) & r16(0xeeaa);
        if (y < 240 && !(ram[status] & 128)) {
            int frame = ram[status+1] ? ram[status+1] : ram[0xfeb3];
            int map = 0xf87e + frame*8;
            if (frame < 8) extra(x + (s16)cart16(map+6), y + 120 + (s16)cart16(map),
                                 cart16(map+2) << 8, cart16(map+4));
        }
        at += step*4;
        status += step*2;
    }
}

/* Repeat only the missing pieces of the two alternating water strips. */
static void water(int first, int stop)
{
    for (int i = first; i < stop; ++i) {
        int a = 0xf800 + 8*i;
        int x = gen_pending.sat_x[i];
        for (int offset = -384; offset <= 384; offset += 192) {
            int k = first;
            while (k < stop && gen_pending.sat_x[k] != x + offset) ++k;
            if (k == stop) extra(x+offset, r16(a)&511, r16(a+2), r16(a+4));
        }
    }
}
/* Decode the same six-byte mapping entries as Render_Sprites for an
   object the retail horizontal bounds rejected. No on-screen bit, object
   allocation, SAT entry or instruction timing is changed. */
static void pieces(int a, int x, int y, int frame)
{
    int flags = ram[(a+4)&65535];
    u32 map = r32(a+12) & 0xffffff;
    if (map >= 0x200000) return;
    int count = 1;
    if (!(flags & 32)) {
        map += (s16)cart16(map + 2*frame);
        count = cart16(map);
        map += 2;
    }
    if (count > 80) return;
    int base = r16(a+10);
    for (int i = 0; i < count && map <= 0x1ffffa; ++i, map += 6) {
        int dy = (s8)rom[map], size = rom[map+1] & 15;
        int dx = (s16)cart16(map+4);
        int tile = (cart16(map+2) + base) ^ ((flags & 3) << 11);
        if (flags & 1) dx = -dx - 8*(1+(size >> 2));
        if (flags & 2) dy = -dy - 8*(1+(size & 3));
        int top = y + dy;
        if (top > -32 && top < 224)
            extra(x + dx + gen_pending.shift_a, top + 128, size << 8, tile);
    }
}

static void margin_object(int a)
{
    int x = (s16)(r16(a+16) - r16(0xee80));
    int radius = ram[(a+7)&65535];
    if (x + radius >= 0 && x - radius < 320) return;
    int mask = r16(0xeeaa);
    int y = ((r16(a+20) - r16(0xee84) + 128) & mask) - 128;
    int frame = ram[(a+34)&65535];
    int multi = ram[(a+4)&65535] & 64;
    if (!multi || frame) pieces(a, x, y, frame);
    if (!multi) return;
    int count = r16(a+22);
    for (int i = 0; i < count && i < 8; ++i) {
        int sub = a + 24 + 6*i;
        x = (s16)(r16(sub) - r16(0xee80));
        y = ((r16(sub+2) - r16(0xee84) + 128) & mask) - 128;
        pieces(a, x, y, ram[(sub+5)&65535]);
    }
}
