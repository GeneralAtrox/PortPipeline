/* The wide picture without an instruction hook: the add-on's margins, fed by the observed instructions of this package.
 * What it draws is the add-on's own code. What differs is where it is called from, and that it has no switch of its own:
 * it follows the shared host's shape, and at 4:3 it keeps nothing and does nothing.
 *
 * Nearest existing: addons/sonic3_widescreen/addon.c - the same observers behind instruction hooks, which a compiled
 * routine never reaches. */
#include <string.h>
#include "gen_native.h"
#include "gen_hook.h"

static int r16(int a) { return ram[a & 65535]*256 + ram[(a+1) & 65535]; }
static u32 r32(int a) { return ((u32)r16(a) << 16) | r16(a+2); }
static int cart16(u32 a) { return a < 0x1fffff ? rom[a]*256 + rom[a+1] : 0; }
#include "../../addons/sonic3_widescreen/s3_margin.h"
#include "../../addons/sonic3_widescreen/s3_animals.h"

static int world, wave, first_group;

static int margin_width(void)
{
    int side = (int)((port_widescreen() - 1.0f)*160 + 0.5f);
    if (side == 53) side = 52; /* established 424-dot 16:9 mode */
    if (side > (GEN_MAX_W-320)/2) side = (GEN_MAX_W-320)/2;
    return side > 0 ? side : 0;
}
#include "../../addons/sonic3_widescreen/s3_spheres.h"

static int level(void)
{
    int mode = ram[0xf600] & 127;
    return (mode == 8 || mode == 12) && !r16(0xffd8) && ram[0xfe10] < 14 &&
           (regs[12] & 7) == 1 && (regs[16] & 3) == 1;
}

static int border(GenBorderRow *rows, const u8 *vsram)
{
    int side = margin_width();
    if (ram[0xf600] == 52 && regs[16] == 1 && r32(0x8400) == 0x9250) {
        if (rows && side) spheres(rows, side, vsram);
        return side;
    }
    /* The loading card has a sprite table of its own and no level display list: plain margins in the same shape. */
    if (side && ram[0xf600] == 0x8c && gen_wide.width > 320 && (ss_word((regs[5]&126)*512+4)&0x780) == 0x500) {
        if (rows) memset(rows, 0, 224*sizeof *rows);
        return (gen_wide.width-320)/2;
    }
    return 0;
}

static void viewport(void)
{
    GenWideState *w = &gen_pending;
    int extent = r16(0x8000)*128, cam = (s16)r16(0xee80), side = margin_width();
    if (!level() || side <= 0) { w->width = 0; return; }
    /* Clamp only at the ends of the layout. An arena's lock moves the curtains, never the shape or the camera. */
    int shift = side;
    if (extent >= 320 + side*2 && cam + 320 + side > extent) shift = cam + 320 + 2*side - extent;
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
        const u8 *scroll = vram + (regs[13] & 63)*1024;
        if (!memcmp(scroll, scroll + 2, 2) && !memcmp(scroll + 4*112, scroll + 4*112 + 2, 2))
            gen_wide.shift_b = gen_wide.shift_a;
        gen_view.hud = gen_next_view.hud;
        gen_view.stream = gen_next_view.stream;
        gen_view.strips = gen_next_view.strips;
    } else gen_view = (GenWideView){0};
    gen_next_view.stream = 0;
    gen_next_view.strips = 0;
    gen_pending.vsram_wrap[1] = 0;
}

static void start_list(void)
{
    if (animal_zone != r16(0xfe10)) {
        clear_animals();
        animal_zone = r16(0xfe10);
    }
    gen_pending.sat_extra_n = gen_pending.sat_valid = 0;
    gen_next_view.hud = 0;
    wave = -1;
    first_group = 1;
}

/* n: the sprite table's next free slot */
static void list_step(u32 pc, int n)
{
    GenWideState *w = &gen_pending;
    int object = m68k.a[0] & 65535;
    if (pc == 0x193b2) {
        gen_next_view.hud = (u8)n;
    } else if (pc == 0x193b8) {
        if (!first_group) return;
        first_group = 0;
        int hud = gen_next_view.hud;
        for (int i = 0; i < n; ++i)
            w->sat_x[i] = (s16)(r16(0xf806 + 8*i) - 128 + (i < hud ? 0 : w->shift_a));
        if (hud) { rings(-1); rings(1); }
    } else { /* the next object, or the end of the lists */
        if (wave >= 0) water(wave, n);
        wave = -1;
        if (pc == 0x19478) { finish_animals(); w->sat_valid = 1; return; }
        world = m68k.d[6] & 4;
        if (world) {
            if (r32(object) == ANIMAL_PC) observe_animal(object);
            margin_object(object);
        }
        if (ram[0xf730] && r32(object) == 0x1cea4) wave = n;
    }
}

/* d2 holds a piece's X before the mask of nine bits. Pieces of a culling object are seen before their test too. */
static void piece(int n, int tested)
{
    GenWideState *w = &gen_pending;
    int x = (s16)m68k.d[2] - 128 + (world ? w->shift_a : (w->width-320)/2);
    if (n >= 80) return;
    if (!tested) w->sat_x[n] = (s16)x;
    else if (world && (x <= w->shift_a-32 || x >= w->shift_a+320)) {
        int a = 0xf800 + n*8;
        extra(x, r16(a)&511, r16(a+2), r16(a+4));
    }
}

void widescreen_reset(void)
{
    clear_animals();
    gen_view = (GenWideView){0};
    gen_wide = gen_pending = (GenWideState){0};
    gen_next_view = (GenWideLatch){0};
    first_group = world = 0;
    wave = -1;
}

void widescreen_init(void)
{
    widescreen_reset();
    gen_wide_prepare = prepare_field;
    gen_border = border;
    gen_side_tile = side_tile;
    gen_wide_keep = &animal_keep;
}

void gen_observer(u32 pc)
{
    if (!margin_width()) { /* the last wide field may still be on its lines: let go of it only in the blanking */
        if ((pc == 0x802 || pc == 0xbbe || pc == 0x4968) && (gen_wide.width || gen_pending.width)) widescreen_reset();
        return;
    }
    unsigned offset = (m68k.a[6] - 0xf800) & 65535;
    int slot = offset < 640 ? (int)(offset >> 3) : 80;
    switch (pc) {
    case 0x802: if (!level()) gen_wide.width = gen_pending.width = 0; break;
    case 0x4968: viewport(); publish(); break;
    case 0xbbe: publish(); break;
    case 0x392d8: viewport(); break;
    case 0x39c42: gen_next_view.stream = 1; break;
    case 0x39d1e: gen_next_view.strips = m68k.a[4] & 0xffffff; break;
    case 0x3b196: gen_pending.vsram_wrap[1] = 1; break;
    case 0x1938e: viewport(); if (gen_pending.width) start_list(); break;
    case 0x193b2: case 0x193b8: case 0x193ce: case 0x19478:
        if (gen_pending.width) list_step(pc, slot);
        break;
    case 0x19702: case 0x1975c: case 0x197cc: case 0x19834:
        if (gen_pending.width) piece(slot, 1);
        break;
    default:
        if (gen_pending.width) piece(slot, 0);
    }
}
