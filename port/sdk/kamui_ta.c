/* PowerVR Tile Accelerator for guests driving the registers, with or without a native SDK handler (bring-up only,
 * docs/RUNTIME_TARGET.md). Polled at vertical blank, before guest calls once active, and in kmiReadRegister.
 *   - SB_C2DST = 1: the transfer happens at once. To the TA (0x10000000..) its words split into lists as the TA reads
 *     them (a PCW header opens its list, sizes as ta_parse.c reads them, an end of list raises that list's interrupt);
 *     to 64-bit texture memory (0x11000000..) a copy; to the YUV converter (0x10800000..) macroblocks. Then bit 19.
 *   - YUV converter (TA_YUV_TEX_BASE/CTRL): each 16x16 macroblock (YUV420 or 422) becomes YUV422 texels at the base,
 *     macroblocks left to right then down; TA_YUV_TEX_CNT counts them, the picture's last raises bit 6 (Sofdec movies).
 *   - An area-4 store-queue send (QACR): its 32 bytes are TA or 64-bit texture input (sq_sent, via port_sq_away).
 *   - An end of list with no list open (a bare end word) raises the end interrupt of the list its PCW names.
 *   - TA_LIST_INIT bit 31: a new scene (undrawn lists kept). STARTRENDER: the lists drawn through pvr_render (autosort
 *     unless ISP_FEED_CFG says presort; palette, stride, fog and untextured background from VRAM), then bits 0..2.
 *   - Interrupts go to the registered SDK handler, else the guest's Holly dispatcher. CALLS_A_FRAME guest calls with no
 *     blank count as a frame of CPU time. Not done: textured backgrounds, 32-bit-path transfers, TA_LIST_CONT.
 * Starts on a TA request, an area-4 send or kamui_hw.c's handler; never beside a native kamui1/2 (PORT_NATIVE_KAMUI). */
#include <stdlib.h>
#include <string.h>
#include "platform.h"
#include "dc_devices.h"
#include "port.h"
#include "pvr_rtt.h"
#include "dc_host.h"
#include "dc_rewind_memory.h"
#include "dc_rewind_region.h" /* the device state rewinds with the guest (game.h brought it before) */
#define R(phys) (((phys) - 0x005f0000u) / 4u)
#define SB_C2DSTAT R(0x005f6800u)
#define SB_C2DLEN R(0x005f6804u)
#define SB_C2DST R(0x005f6808u)
#define SB_PDST R(0x005f7c18u)
#define STARTRENDER R(0x005f8014u)
#define ISP_FEED_CFG R(0x005f8098u)
#define FOG_COL_RAM R(0x005f80b0u)
#define FOG_COL_VERT R(0x005f80b4u)
#define FOG_DENSITY R(0x005f80b8u)
#define FOG_TABLE R(0x005f8200u)
#define TA_LIST_INIT R(0x005f8144u)
#define PAL_RAM_CTRL R(0x005f8108u)
#define TEXT_CONTROL R(0x005f80e4u)
#define PAL_RAM R(0x005f9000u)
#define YUV_BASE R(0x005f8148u)
#define YUV_CTRL R(0x005f814cu)
#define YUV_CNT R(0x005f8150u)
#define YUV_IN 0x10800000u
#define YUV_IN_SIZE 0x00800000u
#define IRQ_YUV_END (1u << 6)
#define PAL_ENTRIES 1024u
#define DMAC_SAR2 0xffa00020u
#define IRQ_RENDER_END 0x7u
#define IRQ_DMA2_END (1u << 19)
#define TA_BASE 0x10000000u
#define TA_POLY_SIZE 0x00800000u
#define TEX64_BASE 0x11000000u
#define AREA_MASK 0x1fffffffu
#define CALLS_A_FRAME 100000u
#define ROUNDS 16
enum { SPRITE_TYPE = 15, MODVOL_TYPE = 17 };
#include "kamui_background.h"
static void (*sdk_raise)(u32);
void holly_ta_raise(u32 bits);
void kamui_ta_start(void (*raise_irq)(u32));
void kamui_ta_poll(void);

typedef struct List {
    u32 slot, n;
} List;

static const u32 k_end_bit[PVRX_LISTS] = {1u << 7, 1u << 8, 1u << 9, 1u << 10, 1u << 21};
static List g_list[PVRX_LISTS], g_ready[PVRX_LISTS], g_pre; /* this scene's lists; a scene not drawn; before a list */
static int g_have_ready, g_open = -1, g_end, g_started;
static u32 g_vtype, g_left, g_pending, g_calls, g_vb, g_scenes, g_dmas, g_time_frames, g_sq_sends, g_raised;
#define REPORT_EVERY 300u /* vertical blanks between the counter lines */

/* "Inside the model" (no nested poll), per host coroutine: a guest thread library (guest_ctx.c) can switch threads
 * inside the kit's vertical-blank wait, and the thread switched to must still have its DMAs and renders seen (PenPen:
 * Sofdec's decoder thread was preempted in that wait; the main thread then waited forever on a YUV DMA). busy_drop: a
 * thread deleted in that wait, or the next coroutine at its address would start out busy. */
#define BUSY_SLOTS 8
static struct { HostCoro *c; int n; } g_busy[BUSY_SLOTS];
static int g_busy_n;
static int busy_slot(const HostCoro *c)
{
    for (int i = 0; i < BUSY_SLOTS; i++)
        if (g_busy[i].n && g_busy[i].c == c) return i;
    return -1;
}
static int busy(void) { return g_busy_n && busy_slot(host_coro_running()) >= 0; }
static void busy_enter(void)
{
    int i = busy_slot(host_coro_running());
    if (i < 0) {
        for (i = 0; i < BUSY_SLOTS && g_busy[i].n; i++) {}
        if (i == BUSY_SLOTS) port_exit("kamui_ta: more coroutines inside the model than it keeps", 1);
        g_busy[i].c = host_coro_running(), g_busy_n++;
    }
    g_busy[i].n++;
}
static void busy_leave(void)
{
    int i = busy_slot(host_coro_running());
    if (i >= 0 && !--g_busy[i].n) g_busy_n--;
}
static void busy_drop(HostCoro *c)
{
    int i = busy_slot(c);
    if (i >= 0) g_busy[i].n = 0, g_busy_n--;
}

static void append(List *l, const u32 *w, u32 n)
{
    if (!n || n > UINT32_MAX - l->n) return;
    u32 *dst = dc_ta_words(l->slot, l->n + n);
    if (!dst) port_exit("kamui_ta: cannot grow vertex list", 1);
    memcpy(dst + l->n, w, n * 4u);
    l->n += n;
}

/* A parameter starts at w: its words, and the list it goes to (opened by a header). */
static u32 param_start(const u32 *w)
{
    u32 pcw = w[0], type = pcw >> 29;
    g_end = type == 0u;
    if (g_end && g_open < 0 && ((pcw >> 24) & 7u) < PVRX_LISTS) /* an empty list: the end names it (Kamui's every frame) */
        g_pending |= k_end_bit[(pcw >> 24) & 7u];
    if (type == 4u || type == 5u) {
        if (g_open < 0) {
            u32 l = (pcw >> 24) & 7u;
            if (l >= PVRX_LISTS) pvr_todo("kamui_ta: a header names list type %u", l), l = 0u;
            g_open = (int)l;
            append(&g_list[l], dc_ta_words(g_pre.slot, 0), g_pre.n);
            g_pre.n = 0;
        }
        if (g_open == PVRX_LIST_OPAQUE_MOD || g_open == PVRX_LIST_TRANS_MOD) return g_vtype = MODVOL_TYPE, 8u;
        if (type == 5u) return g_vtype = SPRITE_TYPE, 8u;
        g_vtype = ta_vertex_type(pcw);
        return ta_header_words(pcw);
    }
    if (type == 7u) return g_vtype >= SPRITE_TYPE ? 16u : ta_vertex_words(g_vtype);
    return 8u;
}

static void ta_input(const u32 *w, u32 n)
{
    while (n) {
        if (!g_left) g_left = param_start(w);
        u32 take = n < g_left ? n : g_left;
        if (g_open >= 0) append(&g_list[g_open], w, take);
        else if ((w[0] >> 29) == 1u || (w[0] >> 29) == 2u) append(&g_pre, w, take); /* a clip before any list */
        w += take, n -= take, g_left -= take;
        if (!g_left && g_end && g_open >= 0) {
            g_pending |= k_end_bit[g_open];
            g_open = -1;
        }
    }
}

static u8 g_yuv[512];
static u32 g_yuv_have, g_yuv_mbs, g_yuv_ctrl, g_yuv_base;

/* One macroblock (g_yuv) into texture memory: YUV422 texels at the base, the picture's rows (yuv_input). */
static void yuv_block(volatile u32 *r, u32 c)
{
    u32 across = (c & 0x3fu) + 1u, down = ((c >> 8) & 0x3fu) + 1u, in422 = (c >> 24) & 1u;
    u32 mx = g_yuv_mbs % across, my = g_yuv_mbs / across, pitch = across * 32u;
    const u8 *u = g_yuv, *v = g_yuv + (in422 ? 128u : 64u), *yb = g_yuv + (in422 ? 256u : 128u);
    u8 *vram = pvr_vram();
    if (my < down) {
        for (u32 y = 0; y < 16u; y++) {
            u32 at = (g_yuv_base + (my * 16u + y) * pitch + mx * 32u) & 0x7ffffcu;
            if (at + 32u > PVRX_VRAM_SIZE) continue;
            for (u32 x = 0; x < 16u; x += 2u) {
                u32 ci = (in422 ? y : y / 2u) * 8u + x / 2u;
                const u8 *yy = yb + ((y / 8u) * 2u + x / 8u) * 64u + (y % 8u) * 8u + x % 8u;
                u8 *o = vram + at + x * 2u;
                o[0] = u[ci], o[1] = yy[0], o[2] = v[ci], o[3] = yy[1];
            }
            pvr_vram_written(at, 32u);
        }
    }
    r[YUV_CNT] = ++g_yuv_mbs;
    if (g_yuv_mbs >= across * down) g_yuv_mbs = 0, g_pending |= IRQ_YUV_END;
}

/* Bytes to the YUV converter's input: whole macroblocks are converted as they complete. */
static void yuv_input(volatile u32 *r, const u8 *p, u32 n)
{
    u32 c = r[YUV_CTRL], need = (c >> 24) & 1u ? 512u : 384u;
    if (c != g_yuv_ctrl || (r[YUV_BASE] & 0xfffff8u) != g_yuv_base) /* a new picture */
        g_yuv_ctrl = c, g_yuv_base = r[YUV_BASE] & 0xfffff8u, g_yuv_mbs = 0, g_yuv_have = 0;
    if ((c >> 16) & 1u) pvr_todo("kamui_ta: the YUV converter's one texture a macroblock mode");
    while (n) {
        u32 take = need - g_yuv_have < n ? need - g_yuv_have : n;
        memcpy(g_yuv + g_yuv_have, p, take);
        g_yuv_have += take, p += take, n -= take;
        if (g_yuv_have == need) g_yuv_have = 0, yuv_block(r, c);
    }
}

static void dma(volatile u32 *r)
{
    u32 dst = r[SB_C2DSTAT] & AREA_MASK, len = r[SB_C2DLEN] & ~3u;
    u32 src = guest_fold(*(volatile u32 *)(uintptr_t)DMAC_SAR2);
    if (!g_dmas++) port_log("kamui_ta: first channel 2 DMA: %u bytes from %08x to %08x\n", len, src, dst);
    if (!len) {
    } else if (!guest_is_ram(src) || !guest_is_ram(src + len - 1u)) {
        pvr_todo("kamui_ta: channel 2 DMA from %08x, not RAM: skipped", src);
    } else if (dst - TA_BASE < TA_POLY_SIZE) {
        ta_input((const u32 *)(uintptr_t)src, len / 4u);
    } else if (dst - TEX64_BASE < PVRX_VRAM_SIZE && dst - TEX64_BASE + len <= PVRX_VRAM_SIZE) {
        memcpy(pvr_vram() + (dst - TEX64_BASE), (const void *)(uintptr_t)src, len);
        pvr_vram_written(dst - TEX64_BASE, len);
    } else if (dst - YUV_IN < YUV_IN_SIZE) {
        yuv_input(r, (const u8 *)(uintptr_t)src, len);
    } else {
        pvr_todo("kamui_ta: channel 2 DMA to %08x not handled yet (the 32-bit path)", dst);
    }
    r[SB_C2DLEN] = 0u;
}

static void list_init(void)
{
    int any = 0;
    for (u32 l = 0; l < PVRX_LISTS; l++) any |= g_list[l].n != 0u;
    if (any && !g_have_ready) { /* the scene before was never drawn: it is what the next render start draws */
        for (u32 l = 0; l < PVRX_LISTS; l++) {
            List t = g_ready[l];
            g_ready[l] = g_list[l];
            g_list[l] = t;
        }
        g_have_ready = 1;
    }
    for (u32 l = 0; l < PVRX_LISTS; l++) g_list[l].n = 0;
    g_pre.n = 0;
    g_open = -1, g_left = 0, g_end = 0;
}
static void render(volatile u32 *r)
{
    PvrTarget target = pvr_fb_target(r + R(0x005f8000u));
    List *src = g_have_ready ? g_ready : g_list;
    PvrPass pass = {0};
    for (u32 l = 0; l < PVRX_LISTS; l++) {
        pass.start[l] = (u32)(uintptr_t)dc_ta_words(src[l].slot, 0);
        pass.end[l] = pass.start[l] + src[l].n * 4u;
        src[l].n = 0;
    }
    g_have_ready = 0;
    pass.autosort = !(r[ISP_FEED_CFG] & 1u);
    pass.z_clear = 1;
    kamui_background(r);
    g_scenes++;
    u16 fog[128];
    for (u32 i = 0; i < 128; ++i) fog[i] = (u16)r[FOG_TABLE + i];
    pvr_set_fog_table(fog);
    pvr_set_fog_color(r[FOG_COL_RAM]);
    pvr_set_fog_vertex(r[FOG_COL_VERT]);
    pvr_set_fog_density(r[FOG_DENSITY]);
    pvr_set_palette_format(r[PAL_RAM_CTRL]); /* palette RAM as Kamui left it (each changes only what differs) */
    pvr_set_palette(0, (const u32 *)&r[PAL_RAM], PAL_ENTRIES);
    pvr_set_stride((r[TEXT_CONTROL] & 31u) * 32u); /* stride textures' row width (Sofdec's movie frames) */
    if (target.sof & PVR_FB_TEXTURE) {
        if (!pvr_render_texture(&pass, &target)) port_exit("TA texture render failed", 1);
    } else {
        (dc_host.render ? dc_host.render : pvr_render)(&pass, 1u);
        gfx_present();
    }
    if (g_scenes <= 3u) port_log("kamui_ta: scene %u drawn at vblank %u\n", g_scenes - 1u, port_vblank_count());
}
/* Check for direct register use even if no library registered an interrupt handler. */
void kamui_ta_vblank(void)
{
    u32 vb = port_vblank_count();
    if (!g_started) {
#ifndef PORT_NATIVE_KAMUI
        volatile u32 *r = guest_hw_regs();
        if (!r || (!(r[TA_LIST_INIT] & 0x80000000u) && !(r[SB_C2DST] & 1u) && !r[STARTRENDER])) return;
        kamui_ta_start(NULL);
#else
        return; /* the native kamui1/kamui2 module draws */
#endif
    }
    if (vb && vb % REPORT_EVERY == 0u)
        port_log("kamui_ta: vblank %u: %u scenes drawn, %u store-queue sends, %u DMAs, %u interrupt calls, %u frames of CPU "
                 "time with no wait\n", vb, g_scenes, g_sq_sends, g_dmas, g_raised, g_time_frames);
    kamui_ta_poll();
}

/* Normal PVR DMA uses SH-4 channel 0, independently of TA channel 2.
 * Complete the transfer and update DMAC before delivering Holly bit 11. */
static void pvr_dma(volatile u32 *r)
{
    u32 dst = r[R(0x005f7c00u)] & AREA_MASK, src = r[R(0x005f7c04u)];
    u32 n = r[R(0x005f7c08u)], readback = r[R(0x005f7c0cu)] & 1u;
    u32 off = dst & (PVRX_VRAM_SIZE - 1u);
    volatile u32 *dmac = (volatile u32 *)(uintptr_t)0xffa00000u;
    if ((src & 0x1c000000u) != 0x0c000000u || n > 0x01000000u - (src & 0xffffffu)
        || (dst & 0x1c000000u) != 0x04000000u || n > PVRX_VRAM_SIZE - off || ((n | off) & 3u)) {
        port_log("PVR DMA: unsupported %08x %08x %08x dir %u\n", src, dst, n, readback);
        port_exit("invalid PVR DMA", 1);
    }
    u8 *ram = (u8 *)(uintptr_t)(0x8c000000u | (src & 0xffffffu));
    port_vram_sync();
    if (dst & 0x01000000u) {
        for (u32 i = 0; i < n; i += 4) {
            u32 at = ((off + i) & 0x3ffffcu) * 2u + (((off + i) >> 20) & 4u);
            if (readback) memcpy(ram + i, pvr_vram() + at, 4);
            else memcpy(pvr_vram() + at, ram + i, 4);
        }
        if (!readback) pvr_vram_written(0, PVRX_VRAM_SIZE);
    } else if (readback) memcpy(ram, pvr_vram() + off, n);
    else {
        memcpy(pvr_vram() + off, ram, n);
        pvr_vram_written(off, n);
    }
    dmac[0] = src + n;
    dmac[2] = 0;
    dmac[3] |= 2u;
    r[SB_PDST] = 0;
    g_pending |= 1u << 11;
}

void kamui_ta_poll(void)
{
    volatile u32 *r = guest_hw_regs();
    if (!r || !g_started || busy()) return;
    busy_enter();
    for (int i = 0; i < ROUNDS; i++) {
        if (r[TA_LIST_INIT] & 0x80000000u) r[TA_LIST_INIT] = 0u, list_init();
        if (r[SB_C2DST] & 1u) dma(r), r[SB_C2DST] = 0u, g_pending |= IRQ_DMA2_END;
        if (r[SB_PDST] & 1u) pvr_dma(r);
        if (r[STARTRENDER]) r[STARTRENDER] = 0u, render(r), g_pending |= IRQ_RENDER_END;
        if (!g_pending) break;
        u32 bits = g_pending;
        g_pending = 0;
        g_raised++;
        if (sdk_raise) sdk_raise(bits);
        else holly_ta_raise(bits);
    }
    busy_leave();
}

void kamui_ta_step(void)
{
    if (busy()) return;
    u32 vb = port_vblank_count();
    if (vb != g_vb) {
        g_vb = vb, g_calls = 0;
    } else if (++g_calls >= CALLS_A_FRAME) { /* a frame of CPU time with no wait for the vertical blank */
        if (!g_time_frames++)
            port_log("kamui_ta: %u guest calls with no vertical blank: a frame of CPU time passed (logged once)\n",
                     CALLS_A_FRAME);
        busy_enter();
        port_wait_vblank();
        busy_leave();
        g_vb = port_vblank_count(), g_calls = 0;
    }
    kamui_ta_poll();
}
/* A store-queue send to area 4 (guest_mem.c port_sq_away): the 32 bytes at phys, the TA's or texture memory's. */
static void sq_sent(u32 phys, const u32 *block)
{
    if (!g_sq_sends++) port_log("kamui_ta: first store-queue send to the TA (%08x)\n", phys);
    if (phys - TA_BASE < TA_POLY_SIZE) {
        ta_input(block, 8u);
    } else if (phys - TEX64_BASE < PVRX_VRAM_SIZE && phys - TEX64_BASE + 32u <= PVRX_VRAM_SIZE) {
        memcpy(pvr_vram() + (phys - TEX64_BASE), block, 32u);
        pvr_vram_written(phys - TEX64_BASE, 32u);
    } else if (phys - YUV_IN < YUV_IN_SIZE) {
        yuv_input(guest_hw_regs(), (const u8 *)block, 32u);
    } else {
        pvr_todo("kamui_ta: a store-queue send to %08x not handled yet", phys);
    }
}

void kamui_ta_start(void (*raise_irq)(u32))
{
    sdk_raise = raise_irq;
    if (g_started) return;
    g_started = 1;
    for (u32 l = 0; l < PVRX_LISTS; ++l) {
        g_list[l].slot = l;
        g_ready[l].slot = PVRX_LISTS + l;
    }
    g_pre.slot = 2 * PVRX_LISTS;
    port_sq_set_ta(sq_sent);
    host_coro_deleted = busy_drop;
    dc_device_start(DC_TA);
    port_log("kamui_ta: the TA's DMA input, list ends and render start are looked at before each guest call (bring-up)\n");
}

/* guest_sq.inc: an area-4 send with no sink yet starts the device, so the scene it opened takes the send. */
int kamui_ta_autostart(void)
{
#ifdef PORT_NATIVE_KAMUI
    return 0;
#else
    volatile u32 *r = guest_hw_regs();
    if (!r) return 0;
    if (!g_started) kamui_ta_start(NULL);
    if (r[TA_LIST_INIT] & 0x80000000u) r[TA_LIST_INIT] = 0u, list_init();
    return 1;
#endif
}
