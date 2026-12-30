/* CPU probe: real buffered Kamui and STARTRENDER paths, with a deterministic
 * offscreen surface in place of the GPU. Completion must follow the VRAM write. */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "game.h"
#include "platform.h"
#include "port.h"
#include "kamui1.h"
#include "pvr_rtt.h"
#include "dc_host.h"
#include "dc_devices.h"
#include "lockstep.h"

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "failed at %d: %s\n", __LINE__, #e); exit(1); } } while (0)
static u32 regs[16384], head[64], words[11][64];
static u8 mem[PVRX_VRAM_SIZE], pixels[512][512][4];
static u32 notices, offset, length, renders, presents, done, stride, raw, checked, drawn;
static PortSqSink send_ta;
DcHost dc_host;
void (*host_coro_deleted)(HostCoro *);
HostCoro *host_coro_running(void) { return NULL; }
void dc_device_start(DcDevice d) { CHECK(d == DC_TA); }
void kamui_ta_start(void (*raise_irq)(u32));
void kamui_ta_poll(void);
void holly_ta_raise(u32 bits) { (void)bits; CHECK(0); }
void port_exit(const char *why, int code) { fprintf(stderr, "%s\n", why); exit(code); }
void port_log(const char *fmt, ...) { CHECK(!strstr(fmt, "precedes") && !strstr(fmt, "wrote") && !strstr(fmt, "DMA:")); }
void pvr_todo(const char *fmt, ...) { port_exit(fmt, 3); }
u32 port_vblank_count(void) { return 1; }
void port_wait_vblank(void) { CHECK(0); }
void dc_rate_count(u32 n) { (void)n; CHECK(0); }
u32 dc_rate_flip(u32 n) { CHECK(0); return n; }
void dc_rate_space(void) { CHECK(0); }
void gfx_present(void) { presents++; }
void port_sq_set_ta(PortSqSink fn) { send_ta = fn; }
int port_sq_direct(int enable) { return enable; }
volatile u32 *guest_hw_regs(void) { return regs; }
u32 guest_fold(u32 at) { return at == 0xac001000u ? (u32)(uintptr_t)head : at; }
int guest_is_ram(u32 at) { (void)at; return 0; }
u32 *dc_ta_words(u32 slot, u32 need) { CHECK(slot < 11 && need <= 64); return words[slot]; }
u32 ta_header_words(u32 pcw) { (void)pcw; return 8; }
u32 ta_vertex_type(u32 pcw) { (void)pcw; return 0; }
u32 ta_vertex_words(u32 type) { (void)type; return 8; }
void port_vram_sync(void) {}
u8 *pvr_vram(void) { return mem; }
void pvr_vram_written(u32 at, u32 n) { notices++; offset = at; length = n; }
void pvr_set_background(const f32 xyz[3][3], const u32 argb[3]) { (void)xyz; (void)argb; }
void pvr_set_fog_table(const u16 f[128]) { (void)f; }
void pvr_set_fog_color(u32 c) { (void)c; }
void pvr_set_fog_vertex(u32 c) { (void)c; }
void pvr_set_fog_density(u32 d) { (void)d; }
void pvr_set_stride(u32 n) { stride = n; }
void pvr_set_palette_format(u32 f) { (void)f; }
void pvr_set_palette(u32 a, const u32 *p, u32 n) { (void)a; (void)p; CHECK(n == 1024); }
void pvr_target_clip(PvrTarget *t) { CHECK(t->x1 == 511 && t->y1 == 511); t->y1 = 479; }
void hw_check_scene(const PvrPass *pass, u32 n) { CHECK(pass && n == 1); checked++; }
void hw_check_rendered(const PvrPass *pass, u32 n) { CHECK(pass && n == 1 && renders == checked); drawn++; }

static void finished(void)
{
    CHECK(drawn == done + 1 && notices == 1 && mem[0x101] == 0xf8);
    done++;
}

int pvr_render_texture(const PvrPass *pass, const PvrTarget *t)
{
    CHECK(pass->z_clear && pass->autosort && stride == 512);
    CHECK(t->pitch == 1024 && (t->ctrl & 7u) == 1 && t->sof == (PVR_FB_TEXTURE | 0x100u));
    if (!raw) {
        CHECK(pass->start[0] == TA_DIRECT_P2 && pass->end[0] == 0xb04416c0u);
        CHECK(pass->end[0] - pass->start[0] == 0x416c0u);
        CHECK(pass->end[2] - pass->start[2] == 160u);
        for (u32 i = 0; i < 5; i++) CHECK(head[i] == k1_list_start(i));
        CHECK(!t->x0 && !t->y0 && t->x1 == 511 && t->y1 == 479);
    } else {
        CHECK(t->x0 == 3 && t->x1 == 15 && t->y0 == 4 && t->y1 == 7);
        CHECK(pass->end[0] - pass->start[0] == 64);
        CHECK(*(const u32 *)(uintptr_t)pass->start[0] == 0x80000000u);
    }
    renders++;
    return pvr_target_store(t, &pixels[0][0][0], sizeof pixels[0]);
}

int pvr_render_buffered(const PvrPass *p, const PvrLateUpload *uploads, u32 n)
{
    CHECK(!n && uploads && done == 1);
    for (u32 i = 0; i < 5; i++) CHECK(p->start[i] == p->end[i]);
    renders++;
    return 1;
}

int pvr_render(const PvrPass *p, u32 n)
{
    CHECK(raw && n == 1 && p->end[0] == p->start[0]);
    renders++;
    return 1;
}

static void formats(void)
{
    /* RGBA f8,80,18,ab. Two pixels on each of two rows, with leading,
     * trailing and inter-row sentinel bytes. */
    const u32 expected[] = {0xfe03, 0xfc03, 0xaf81, 0xfe03, 0xf88018, 0x80f88018, 0xabf88018};
    u8 src[4][24] = {{0}};
    for (u32 y = 1; y <= 2; y++)
        for (u32 x = 1; x <= 2; x++) memcpy(&src[y][4*x], "\xf8\x80\x18\xab", 4);
    for (u32 mode = 0; mode < 7; mode++) {
        PvrTarget t = {PVR_FB_TEXTURE | 64u, mode | 0xab8000u, 16, 1, 1, 2, 2};
        u32 b = mode < 4 ? 2 : mode == 4 ? 3 : 4;
        memset(mem, 0xcd, 160);
        notices = 0;
        CHECK(pvr_target_store(&t, src[0], 24));
        CHECK(notices == 1 && offset == 80+b && length == 16+2*b);
        for (u32 i = 0; i < 160; i++) {
            u32 x = i % 16;
            int inside = i >= 80 && i < 112 && x >= b && x < 3*b;
            CHECK(mem[i] == (inside ? (u8)(expected[mode] >> (8 * (x % b))) : 0xcd));
        }
    }
    PvrTarget last = {PVR_FB_TEXTURE | (PVRX_VRAM_SIZE-8), 0xac0003, 8, 1, 0, 2, 1};
    notices = 0;
    CHECK(pvr_target_store(&last, src[0], 24));
    CHECK(notices == 2 && offset == 0 && length == 6 && mem[3] == 0x7e);
    last.pitch = 4;
    CHECK(!pvr_target_store(&last, src[0], 24));
    last.pitch = 8; last.ctrl = 7;
    CHECK(!pvr_target_store(&last, src[0], 24) && notices == 2);
}

static void irq(u32 bits)
{
    CHECK((bits & 7u) == 7 && !regs[0x8014 / 4] && notices == 2);
    CHECK(renders == 3 + presents && presents <= 1);
    done++;
}

int main(void)
{
    formats();
    notices = 0;
    K1SysConfig cfg = {0};
    cfg.vertex_buffer = 0xac001000u;
    cfg.vertex_buffer_size = 65536;
    cfg.list_share[2] = 100;
    cfg.flags = K1_CONFIG_BUFFER_MODEL;
    cfg.buffer_model = K1_BUFFER_DIRECT;
    CHECK(kmSetSystemConfiguration(&cfg) == K1_OK);
    k1_render_done = finished;
    regs[K1_TEXT_CTRL] = 16;
    head[0] += 0x416c0;
    head[2] += 160;
    k1_note_upload(0x100, 1024, 1);
    pixels[0][0][0] = 255;
    K1Surface s = {0x0b010002, 1, 1u << 27, 512, 512, 0x80000, 16, 0x100, 0, 0};
    s.flags |= 4;
    CHECK(kmRenderTexture(&s) == K1_ERROR && !done && head[0] == 0xb04416c0u);
    s.flags = 16;
    CHECK(kmRenderTexture(&s) == K1_OK && done == 1 && renders == 1);
    CHECK(offset == 0x100 && length == 480*1024 && !presents);
    CHECK(!regs[0x6804/4] && !regs[0x6808/4] && kmRender() == K1_OK && done == 2 && !presents);
    raw = 1;
    kamui_ta_start(irq);
    u32 block[8] = {0x80000000u};
    send_ta(0x10000000u, block);
    block[0] = 0;
    send_ta(0x10000000u, block);
    regs[0x8144/4] = 0x80000000u;
    regs[0x8060/4] = PVR_FB_TEXTURE | 0x100;
    regs[0x8048/4] = 9;
    regs[0x804c/4] = 128;
    regs[0x8068/4] = (15u << 16) | 3;
    regs[0x806c/4] = (7u << 16) | 4;
    regs[0x8014/4] = 1;
    kamui_ta_poll();
    CHECK(!presents && done == 3 && offset == 0x1106 && length == 3098);
    regs[0x8060/4] = 0x100;
    regs[0x8014/4] = 1;
    kamui_ta_poll();
    CHECK(presents == 1 && done == 4 && notices == 2);
    return 0;
}
