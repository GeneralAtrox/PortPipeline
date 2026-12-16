/* The SCU (0x05fe0000): interrupt mask and status, the three DMA levels, the timers' registers, the DSP's port.
 * An interrupt source sets its IST bit (sat_scu_raise); sat_sys.c delivers the unmasked ones. DMA runs when started
 * (immediate start factor, or the game starting it by hand) and raises its end interrupt. */
#include <string.h>
#include "sat.h"
#include "sat_sys.h"

#define SCU_LO 0x05fe0000u
#define SCU_HI 0x05ff0000u
enum { T0C = 0x90 / 4, TIMER0_IRQ = 3 };

static u32 g_reg[0x100 / 4];
static u32 g_ist, g_ims = 0xffffffffu;
static u32 g_timer0_count;

u32 sat_scu_deliverable(void) { return g_ist & ~g_ims & 0x3fffu; }
void sat_scu_ack(u32 bit) { g_ist &= ~(1u << bit); }
void sat_scu_state(u32 *ims, u32 *ist) { *ims = g_ims; *ist = g_ist; }
void sat_scu_set_ims(u32 mask) { g_ims = mask; }
void sat_scu_raise(u32 bit)
{
    g_ist |= 1u << bit;
    if (bit == 1u) { /* VBlank-out clears Timer 0 and can itself match a compare of zero. */
        g_timer0_count = 0;
        if (!g_reg[T0C]) g_ist |= 1u << TIMER0_IRQ;
    }
}

u32 sat_scu_timer0_compare(void) { return g_reg[T0C]; }

int sat_scu_timer0_match(u32 hblanks)
{
    /* The CPU polls can straddle several HBlank-in edges. Test the entire interval. */
    u32 compare = g_reg[T0C];
    int match = compare > g_timer0_count && compare <= hblanks;
    if (hblanks > g_timer0_count) g_timer0_count = hblanks;
    return match;
}

static u32 add_value(u32 code)
{
    static const u32 tbl[8] = {0, 2, 4, 8, 16, 32, 64, 128};
    return tbl[code & 7u];
}

/* A write to the B-bus (sound, VDP1, VDP2: 0x05a00000..0x05fdffff) is two 16-bit writes per 32-bit word, each stepping the
 * destination by the write add value; anywhere else it is one 32-bit write and one step. */
static int is_bbus(u32 a)
{
    a &= 0x1fffffffu;
    return a >= 0x05a00000u && a < 0x05fe0000u;
}

static void dma_put(u32 *dst, u32 v, u32 add)
{
    if (is_bbus(*dst)) {
        wr16(*dst, v >> 16);
        *dst += add;
        wr16(*dst, v & 0xffffu);
        *dst += add;
    } else {
        wr32(*dst, v);
        *dst += add;
    }
}

/* The DMA reads with sat_dma_rd32, not rd32: a CPU's cache-through read counts as a poll of a flag, a step of --det's clock
 * every 256 of them, so the 96 KB each Robo Pit movie frame moves inside VDP1's memory (the decoder's picture to the
 * sprite's texture) cost the game two vertical blanks, and the movies showed a frame every 3 blanks where the original
 * shows one every 2. The SCU moves it in about 2 ms. */
static void dma_run(int lv)
{
    u32 *r = g_reg + lv * 8, src, dst, cnt, ad = r[3], md = r[5];
    u32 src_add = (ad & 0x100u) ? 4u : 0u, dst_add = add_value(ad);
    static int nlog;
    if (nlog++ < 20) port_log("scu: vb %u dma level %d: read %08x write %08x count %x add %x mode %08x\n", sat_vblank_count(), lv, r[0], r[1], r[2], ad, md);
    if (md & 0x1000000u) { /* indirect: a table at the write address of {count, dst, src|end<<31} */
        u32 tbl = r[1];
        for (int n = 0; n < 4096; n++, tbl += 12) {
            u32 c = rd32(tbl), d = rd32(tbl + 4), s = rd32(tbl + 8), last = s >> 31;
            s &= 0x7fffffffu;
            for (u32 i = 0; i < c; i += 4, s += src_add) dma_put(&d, sat_dma_rd32(s), dst_add);
            if (last) break;
        }
    } else {
        src = r[0];
        dst = r[1];
        cnt = r[2] ? r[2] : (lv == 0 ? 0x100000u : 0x1000u);
        for (u32 i = 0; i < cnt; i += 4, src += src_add) dma_put(&dst, sat_dma_rd32(src), dst_add);
        if (md & 0x10000u) r[0] = src;
        if (md & 0x100u) r[1] = dst;
    }
    r[4] &= ~0x100u;
    sat_scu_raise(lv == 0 ? 11u : lv == 1 ? 10u : 9u);
}

#include "sat_scu_dsp.h"

static u32 scu_read(u32 p, u32 size)
{
    u32 o = p - SCU_LO, v;
    (void)size;
    if (o == 0xa4u) return g_ist;
    if (o == 0xa0u) return g_ims;
    if (o == 0xc8u) return 4u; /* SCU version */
    if (o == 0x7cu) return 0u; /* DMA status: idle */
    if (o >= 0x80u && o <= 0x8cu) return dsp_read(o);
    v = g_reg[(o >> 2) & 63u];
    return v;
}

static void scu_write(u32 p, u32 size, u32 value)
{
    u32 o = (p - SCU_LO) & ~3u;
    if (size == 1u) value <<= 8u * (3u - ((p - SCU_LO) & 3u));
    else if (size == 2u) value <<= 8u * (2u - ((p - SCU_LO) & 2u));
    if (o >= 0x80u && o <= 0x8cu) {
        dsp_write(o, value);
        return;
    }
    if (o == 0xa0u) { g_ims = value; return; }
    if (o == 0xa4u) { g_ist &= value; return; } /* a 0 bit clears */
    g_reg[(o >> 2) & 63u] = o == 4u * T0C ? value & 0x3ffu : value;
    if (o < 0x60u && (o & 0x1fu) == 0x10u && (value & 0x100u)) { /* DnEN: enable */
        int lv = (int)(o >> 5);
        u32 mode = g_reg[lv * 8 + 5] & 7u;
        if ((value & 1u) && mode == 7u) dma_run(lv); /* immediate */
        else if (mode == 7u) dma_run(lv);
    }
}

void sat_scu_init(void)
{
    memset(&dsp, 0, sizeof dsp);
    memset(g_reg, 0, sizeof g_reg);
    g_reg[T0C] = 0x3ffu; /* Reset value unspecified, start outside the scanline range. */
    g_timer0_count = 0;
    g_ist = 0;
    g_ims = 0xffffffffu;
    sat_map(SCU_LO, SCU_HI, "SCU", scu_read, scu_write);
}

void sat_scu_dev_state(SatSt *io) { sat_st(io, g_reg, sizeof g_reg), sat_st(io, &g_ist, 4), sat_st(io, &g_ims, 4); }
void sat_scu_timer0_state(SatSt *io) { sat_st(io, &g_timer0_count, 4); }

/* Separate optional block so states predating DSP execution still load. */
void sat_scu_dsp_state(SatSt *io)
{
    if (!io) {
        memset(&dsp, 0, sizeof dsp);
        return;
    }
    sat_st(io, &dsp, sizeof dsp);
    if (sat_st_loading(io)) {
        dsp.pc &= 255u;
        dsp.host &= 255u;
        dsp.top &= 255u;
        dsp.lop &= 4095u;
        for (u32 i = 0; i < 4; i++) dsp.ct[i] &= 63u;
    }
}

#include "sat_qa_snapshot.h"
void sat_snapshot_scu(QaScu *s)
{
    static const u8 levels[] = {15, 14, 13, 12, 11, 10, 9, 8, 8, 6, 6, 5, 3, 2};
    for (u32 i = 0; i < 3; ++i) {
        const u32 *r = g_reg + 8*i;
        QaDma *d = &s->dma[i];
        d->src = r[0], d->dst = r[1], d->count = r[2];
        d->src_inc = r[3] & 0x100 ? 4 : 0;
        d->dst_inc = add_value(r[3]);
        d->src_update = (r[5] >> 16) & 1, d->dst_update = (r[5] >> 8) & 1;
        d->enabled = (r[4] >> 8) & 1, d->trigger = r[5] & 7, d->indirect = (r[5] >> 24) & 1;
    }
    memcpy(s->program, dsp.code, sizeof s->program);
    memcpy(s->data, dsp.md, sizeof s->data);
    s->pc = (u8)dsp.pc, s->address = (u8)dsp.host, s->next = dsp.code[s->pc];
    s->sign = !!(dsp.status & DSP_S), s->zero = !!(dsp.status & DSP_Z);
    s->carry = !!(dsp.status & DSP_C), s->ended = !!(dsp.status & DSP_E);
    for (u32 i = 0; i < 4; ++i) s->ct[i] = (u8)dsp.ct[i];
    s->acc = dsp.a, s->product = dsp.p, s->x = dsp.x, s->y = dsp.y;
    s->ra = dsp.ra, s->wa = dsp.wa, s->lop = (u16)dsp.lop, s->top = (u8)dsp.top;
    s->mask = g_ims, s->status = g_ist;
    for (u8 i = 0; i < sizeof levels; ++i)
        if (sat_scu_deliverable() & (1u << i)) { s->irq = i, s->level = levels[i]; break; }
    s->timer = (u16)g_timer0_count, s->compare = (u16)g_reg[T0C];
    s->reload = (u16)g_reg[T0C+1], s->enable = g_reg[T0C+2] & 1, s->mode = (g_reg[T0C+2] >> 8) & 1;
    s->wram = 1;
}
