/* All hooks are observers. Changing the guest display list also changes
   object activation, game timing and the art sharing a pattern slot. */
#include <string.h>
#include "gen_hook.h"
#include "port_addon.h"
#include "present.h"
#include <sonic3_widescreen.inc>

extern const PortAddon sonic3_widescreen;
static int r16(int a) { return ram[a & 65535]*256 + ram[(a+1) & 65535]; }
static u32 r32(int a) { return ((u32)r16(a) << 16) | r16(a+2); }
static int cart16(u32 a) { return a < 0x1fffff ? rom[a]*256 + rom[a+1] : 0; }
#include "s3_margin.h"
#include "s3_animals.h"

static int world, hud, wave, first_group, stream_bg;
static u32 strip_table;
static int level(void)
{
    int mode = ram[0xf600] & 127;
    return (mode == 8 || mode == 12) && !r16(0xffd8) && ram[0xfe10] < 14 &&
           (regs[12] & 7) == 1 && (regs[16] & 3) == 1;
}

static int margin_width(void)
{
    int side = (int)((port_widescreen() - 1.0f)*160 + 0.5f);
    if (side == 53) side = 52; /* established 424-dot 16:9 mode */
    if (side > (GEN_MAX_W-320)/2) side = (GEN_MAX_W-320)/2;
    return side > 0 ? side : 0;
}

#include "s3_spheres.h"

static int border(GenBorderRow *rows, const u8 *vsram)
{
    if (ram[0xf600] == 52 && regs[16] == 1 && r32(0x8400) == 0x9250) {
        int side = margin_width();
        if (rows && side) spheres(rows, side, vsram);
        return side;
    }
    /* The loading card uploads its own SAT without publishing a level
       display list. Ignore the previous level's piece offsets and layout
       until the first gameplay list is latched. Keep the texture size. */
    if (ram[0xf600] == 0x8c && gen_wide.width > 320 &&
        (ss_word((regs[5]&126)*512+4)&0x780) == 0x500) {
        if (rows) memset(rows, 0, 224*sizeof *rows);
        return (gen_wide.width-320)/2;
    }
    return 0;
}

static void viewport(void)
{
    GenWideState *w = &gen_pending;
    int extent = r16(0x8000)*128;
    int cam = (s16)r16(0xee80);
    int side = margin_width();
    if (!level() || side <= 0) { w->width = 0; return; }
    /* Clamp only at the layout boundary. Arena locks move the curtains
       in prepare_field without changing the output size or guest camera. */
    int shift = side;
    if (extent >= 320 + side*2 && cam + 320 + side > extent)
        shift = cam + 320 + 2*side - extent;
    if (shift > cam) shift = cam;
    if (shift < 0) shift = 0;
    if (shift > side*2) shift = side*2;
    w->width = (u16)(320 + side*2);
    w->shift_a = (s16)shift;
    w->shift_b = (s16)(r16(0xfe10) == 0 && !r16(0xeec2) ? side : shift);
}

static void publish(void)
{
    if (!level()) gen_pending.width = 0;
    gen_wide = gen_pending;
    publish_animals();
    if (gen_wide.width) {
        int scroll = (regs[13] & 63)*1024;
        if (!memcmp(vram + scroll, vram + scroll + 2, 2) &&
            !memcmp(vram + scroll + 4*112, vram + scroll + 4*112 + 2, 2))
            gen_wide.shift_b = gen_wide.shift_a;
        gen_view.hud = (u8)hud;
        gen_view.stream = (u8)stream_bg;
        gen_view.strips = strip_table;
    } else gen_view = (GenWideView){0};
    stream_bg = 0;
    strip_table = 0;
    gen_pending.vsram_wrap[1] = 0;
}

static int slot(void)
{
    unsigned offset = (m68k.a[6] - 0xf800) & 65535;
    return offset < 640 ? (int)(offset >> 3) : 80;
}

static void sprites(u32 pc)
{
    GenWideState *w = &gen_pending;
    int n = slot(), side = (w->width-320)/2;
    int x = (s16)m68k.d[2] - 128 + (world ? w->shift_a : side);
    switch (pc) {
    case 0x1938e:
        if (animal_zone != r16(0xfe10)) {
            clear_animals();
            animal_zone = r16(0xfe10);
        }
        w->sat_extra_n = w->sat_valid = 0;
        hud = 0;
        wave = -1;
        first_group = 1;
        break;
    case 0x193b2: hud = n; break;
    case 0x193b8:
        if (!first_group) break;
        first_group = 0;
        for (int i = 0; i < n; ++i)
            w->sat_x[i] = (s16)(r16(0xf806 + 8*i) - 128 + (i < hud ? 0 : w->shift_a));
        if (hud) { rings(-1); rings(1); }
        break;
    case 0x193ce:
    case 0x19478:
        if (wave >= 0) water(wave, n);
        wave = -1;
        if (pc == 0x19478) { finish_animals(); w->sat_valid = 1; break; }
        world = m68k.d[6] & 4;
        if (world) {
            int a = m68k.a[0] & 65535;
            if (r32(a) == ANIMAL_PC) observe_animal(a);
            margin_object(a);
        }
        if (ram[0xf730] && r32((int)m68k.a[0] & 65535) == 0x1cea4) wave = n;
        break;
    case 0x19702: case 0x1975c: case 0x197cc: case 0x19834:
        /* A multi-piece object straddling the boundary can have individual
           pieces rejected just before the guest stores their X coordinate. */
        if (world && n < 80 && (x <= w->shift_a-32 || x >= w->shift_a+320)) {
            int a = 0xf800 + n*8;
            extra(x, r16(a)&511, r16(a+2), r16(a+4));
        }
        break;
    default: /* Unmasked D2 at the final piece store, before ANDI.W where present. */
        if (n < 80) w->sat_x[n] = (s16)x;
    }
}

static int enter(u32 pc)
{
    if (pc == 0x802) {
        if (!level()) gen_wide.width = gen_pending.width = 0;
    } else if (pc == 0x392d8 || pc == 0x4968 || pc == 0x1938e) {
        viewport();
        if (pc == 0x4968) publish();
        if (pc == 0x1938e && gen_pending.width) sprites(pc);
    } else if (pc == 0xbbe) publish();
    else if (pc == 0x39c42) stream_bg = 1;
    else if (pc == 0x39d1e) strip_table = m68k.a[4] & 0xffffff;
    else if (pc == 0x3b196) gen_pending.vsram_wrap[1] = 1;
    else if (gen_pending.width) sprites(pc);
    return 0;
}

static int available(void)
{
    for (unsigned i = 0; i < sizeof hashes / sizeof hashes[0]; ++i)
        if (gen_rom_hash() == hashes[i]) return 1;
    return 0;
}
static void reset(void)
{
    clear_animals();
    gen_view = (GenWideView){0};
    gen_wide = gen_pending = (GenWideState){0};
    strip_table = stream_bg = first_group = hud = world = 0;
    wave = -1;
}
static int init(void)
{
    if (!available() || !gen_hook_add(&sonic3_widescreen, hook_pcs,
                                      sizeof hook_pcs / sizeof hook_pcs[0], enter)) return 0;
    reset();
    gen_wide_prepare = prepare_field;
    gen_border = border;
    gen_side_tile = side_tile;
    gen_wide_keep = &animal_keep;
    return 1;
}
static void detach(void)
{
    gen_wide_prepare = NULL;
    gen_border = NULL;
    gen_side_tile = NULL;
    gen_wide_keep = NULL;
    gen_hook_remove(&sonic3_widescreen);
    reset();
}
const PortAddon sonic3_widescreen = {
    "sonic3_widescreen", "16:9 &widescreen", "Widescreen through 21:9 for main zones and Blue Spheres",
    "Display", 1, PORT_ADDON_LIVE, available, init, detach, reset, NULL
};
