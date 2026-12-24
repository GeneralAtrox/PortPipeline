#include "gba_port.h"
#include "console.h"
#include "present.h"
#include "present_cpu.h"
#include "scene_dump.h"
#include "scene_json.h"

#include <string.h>

#ifndef GBA_GAME_NAME
#define GBA_GAME_NAME "Game Boy Advance"
#endif

static ID3D11Texture2D *s_texture;
const PortConsole port_console = {
    "gba", "Game Boy Advance", GBA_GAME_NAME, "GBA port 1",
    GBA_W, GBA_H, 60, PORT_CONSOLE_FCAP | PORT_CONSOLE_SPEED | PORT_CONSOLE_STEP_LITE, 0, NULL
};
const PortOptions port_console_options = {NULL, 0};
#ifndef GBA_GAME_OPTIONS
const PortOptions port_game_options = {NULL, 0};
const PortMenuItem *game_menu_extra(unsigned *count) { *count = 0; return NULL; }
#endif

const SceneField scene_fields[1] = {{0}};
const u32 scene_field_count = 0;
const char *const scene_task_keys[1] = {0};
const u32 scene_task_count = 0;
const SceneRule scene_rules[1] = {{0}};
const u32 scene_rule_count = 0;
const SceneCount scene_counts[1] = {{0}};
const u32 scene_count_count = 0;
const u32 scene_log_every = 0;
const char scene_root[] = "";

u32 port_vblank_count(void) { return gba_machine.frames; }
int port_extra_drawing(void) { return 0; }
const u8 *console_guest_ptr(u32 addr, u32 size) { return gba_guest_ptr(&gba_machine, addr, size); }
static unsigned io16(unsigned at) { return gba_le16(gba_machine.io + at); }
void console_scene_extra(struct Json *j)
{
    const Gba *g = &gba_machine;
    json_f(j, ",\n    \"vcount\": %u,\n    \"lcd\": {\"dispcnt\": \"%04x\", \"dispstat\": \"%04x\", \"bgcnt\": [\"%04x\", \"%04x\", \"%04x\", \"%04x\"], "
              "\"winin\": \"%04x\", \"winout\": \"%04x\", \"bldcnt\": \"%04x\"}",
           g->line, io16(0), io16(4), io16(8), io16(10), io16(12), io16(14), io16(0x48), io16(0x4a), io16(0x50));
    json_f(j, ",\n    \"irq\": {\"enable\": \"%04x\", \"request\": \"%04x\", \"master\": %u}, \"halted\": %u,\n    \"dma\": [",
           io16(0x200), io16(0x202), io16(0x208) & 1, g->halted);
    for (unsigned i = 0; i < 4; i++)
        json_f(j, "%s{\"on\": %u, \"control\": \"%04x\", \"src\": \"%08x\", \"dst\": \"%08x\", \"count\": %u}", i ? ", " : "",
               io16(0xba + 12 * i) >> 15, io16(0xba + 12 * i), g->dma[i].src, g->dma[i].dst, g->dma[i].count);
    json_put(j, "],\n    \"timers\": [");
    for (unsigned i = 0; i < 4; i++)
        json_f(j, "%s{\"control\": \"%04x\", \"counter\": %u, \"reload\": %u}", i ? ", " : "", io16(0x102 + 4 * i),
               g->timer[i].counter, g->timer[i].reload);
    json_put(j, "]");
}
static void telemetry(ConsoleTelemetry *t, struct Json *x)
{
    t->underruns = gba_audio_gaps();
    json_f(x, ",\"lcd\":{\"dispcnt\":%u,\"halted\":%u}", io16(0), gba_machine.halted);
}
void gba_telemetry_begin(void) { console_telemetry = telemetry; }
void console_replay_args(struct Json *j, int after)
{
    if (!after) scene_carry(j, "--rom", 1);
}

int console_capture_bmp(const char *path)
{
    uint8_t header[54] = { 'B', 'M' };
    uint8_t row[GBA_W * 3];
    size_t written;
    FILE *file = port_fopen(path, "wb");
    if (!file) return 0;
    gba_put32(header + 2, 54 + GBA_W * GBA_H * 3);
    gba_put32(header + 10, 54);
    gba_put32(header + 14, 40);
    gba_put32(header + 18, GBA_W);
    gba_put32(header + 22, GBA_H);
    gba_put16(header + 26, 1);
    gba_put16(header + 28, 24);
    written = fwrite(header, 1, sizeof header, file);
    for (unsigned y = GBA_H; y; --y) {
        for (unsigned x = 0; x < GBA_W; ++x) {
            u32 rgba = gba_machine.rgba[y - 1][x];
            row[x * 3] = (uint8_t)(rgba >> 16);
            row[x * 3 + 1] = (uint8_t)(rgba >> 8);
            row[x * 3 + 2] = (uint8_t)rgba;
        }
        written += fwrite(row, 1, sizeof row, file);
    }
    return fclose(file) == 0 && written == 54 + GBA_W * GBA_H * 3;
}

/* The LCD sampled to w x h RGB8 (--step-ipc shot_rgb): read from RAM, no file. */
int console_capture_rgb(u8 *rgb, u32 w, u32 h)
{
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++, rgb += 3) {
            u32 c = gba_machine.rgba[y * GBA_H / h][x * GBA_W / w];
            rgb[0] = (u8)c, rgb[1] = (u8)(c >> 8), rgb[2] = (u8)(c >> 16);
        }
    return 1;
}

void console_view(PortView *v) { cpu_present_view(v); }
void console_watch(u32 word, u32 tick) { (void)word; (void)tick; }
int console_poke(u32 addr, u8 value)
{
    if (addr >> 24 != 2 && addr >> 24 != 3) return 0;
    gba_write8(&gba_machine, addr, value);
    return 1;
}
int console_lockstep_pad(HostPad *pad) { (void)pad; return 0; }
s32 console_lockstep_timer(s32 live) { return live; }
int console_lockstep_time(HostTime *t) { (void)t; return 0; }
const PortMenuItem *console_menu_extra(unsigned *count) { *count = 0; return NULL; }
void console_pads_changed(void) {}

const PortAction *console_actions(unsigned *count)
{
    /* The action slots are KEYINPUT bits 0 through 9. */
    static const PortAction actions[] = {
        {"a", "A"}, {"b", "B"}, {"select", "BACK"}, {"start", "START"},
        {"right", "RIGHT"}, {"left", "LEFT"}, {"up", "UP"}, {"down", "DOWN"},
        {"r", "RB"}, {"l", "LB"}
    };
    *count = (unsigned)(sizeof actions / sizeof actions[0]);
    return actions;
}

int console_check_image(const char *image)
{
    FILE *file = image ? port_fopen(image, "rb") : NULL;
    long bytes;
    if (!file) return PORT_EXIT_DISC;
    bytes = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
    fclose(file);
    return bytes >= 192 && bytes <= 0x2000000L ? 0 : PORT_EXIT_OTHER_GAME;
}
int console_install(const char *image, const char *work, const char *assets)
{
    (void)image; (void)work; (void)assets;
    return -1;
}

int console_present_option(const char *a, const char *v) { (void)a; (void)v; return 0; }
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void)
{
    if (s_texture) ID3D11Texture2D_Release(s_texture);
    s_texture = NULL;
}
int console_widens(void) { return 0; }
int extra_interp(void) { return 0; }
void extra_set_fps(unsigned fps) { cpu_present_set_fps(fps); }
unsigned extra_fps(void) { return cpu_present_fps(); }

int gba_video_open(void)
{
    D3D11_TEXTURE2D_DESC d = {0};
    if (!g_gfx.aspect_set) gfx_set_aspect("3:2");
    if (!cpu_present_open()) return 0;
    d.Width = GBA_W;
    d.Height = GBA_H;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &s_texture));
}

void gba_video_post(void)
{
    f32 aspect;
    gfx_lock();
    /* The base fits its logical screen with these factors. Use the LCD's
       3:2 shape for that screen, including when the output aspect changes. */
    aspect = (f32)g_gfx.frame_w * GBA_H / ((f32)g_gfx.frame_h * GBA_W);
    g_gfx.wide_k = aspect > 1.0f ? aspect : 1.0f;
    g_gfx.tall_k = aspect < 1.0f ? 1.0f / aspect : 1.0f;
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)s_texture, 0, NULL,
                                         gba_machine.rgba, GBA_W * 4, 0);
    gfx_unlock();
    cpu_present_post_gpu(s_texture, GBA_W, GBA_H, GBA_W, GBA_H, gba_machine.frames, GBA_W);
}
