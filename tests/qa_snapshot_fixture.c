/* Exercise the real Win32 writer, DC emitter and DCTA encoder with synthetic devices, and an Xbox GPU pack's layout. */
#include <stdlib.h>
#include <string.h>
#include "pvr_fcap.h"
#include "aica_arm.h"
#include "dc_qa_snapshot.h"
#include "sh4_context.h"
#include "qa_snapshot.h"
#include "qa_snapshot_xbox.h"
#include "qa_export.h"
#include "console.h"

static u8 vram[PVRX_VRAM_SIZE], aram[AICA_RAM_SIZE], boot[32], command[32];
static u32 block[16384], sp = 0x8c00f400;
static u64 ticks = 46875000;
u8 g_aica_regs[AICA_REG_SIZE], port_sq_hw[64];
u32 port_sh4_fpul;
PvrState g_pvr;
GfxState g_gfx;

u8 *pvr_vram(void) { return vram; }
u8 *aica_ram(void) { return aram; }
u32 pvr_palette_entry(u32 i) { return i + 1; }
u32 pvr_palette_format(void) { return 1; }
void dc_snapshot_arm(u32 out[17]) { memset(out, 0, 68); }
void dc_snapshot_envelopes(void *p) { memset(p, 1, 64 * 36); }
void *dc_p4_block(u32 i) { (void)i; return block; }
void *dc_utlb_array(u32 i) { (void)i; return block; }
volatile u32 *guest_hw_regs(void) { return block; }
void port_vram_sync(void) {}
int port_in_vblank_task(void) { return 0; }
u32 sh4_stc_vbr(void) { return GUEST_RAM_BASE; }
u32 *port_tx_floor(void) { return &sp; }
u32 guest_fold(u32 addr) { return addr; }
void sh4_context_save(Sh4Context *c) { memset(c, 0, sizeof *c); }
const u8 *port_boot_image(u32 *n) { *n = sizeof boot; return boot; }
void port_wait_vblank(void) { dc_snapshot_vblank(60); }
void port_log(const char *fmt, ...) { (void)fmt; }
void port_exit(const char *why, int code) { fprintf(stderr, "%s\n", why); exit(code); }
void qa_clock_epoch(void) {}
u64 *host_virt_ptr(void) { return &ticks; }
int port_sha256_hex(const void *p, size_t n, char hash[65]) { return pvr_gpu_pack_sha256(p, (u32)n, hash); }
int port_pad_player(int i, HostPad *pad) { *pad = (HostPad){0}; pad->buttons = vram[0]; return !i; }
void host_pad_right_stick(u32 i, s8 *x, s8 *y) { *x = (s8)i; *y = -1; }

int g_work_on;
u64 g_work_now[WC_N];
const PortConsole port_console = {0};
int console_capture_bmp(const char *path) { (void)path; return 0; }
int host_headless(void) { return 1; }
const char *host_data_folder(void) { return "."; }
void host_notice(const char *s) { (void)s; }
void gfx_lock(void) {}
void gfx_unlock(void) {}

/* Exercise the real exporter without a swap chain. During the gather the
 * only bound output is a UAV. The colour texture changes at resolve. */
static int lists(void)
{
    D3D11_TEXTURE2D_DESC d = {0};
    ID3D11UnorderedAccessView *uav;
    const float black[4] = {0, 0, 0, 1}, red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
    d.Width = d.Height = 2;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                 &g_gfx.dev, NULL, &g_gfx.ctx)) ||
        FAILED(g_gfx.dev->lpVtbl->CreateTexture2D(g_gfx.dev, &d, NULL, &g_gfx.draw))) return 0;
    g_gfx.frame = g_gfx.draw;
    ID3D11Resource *res = (ID3D11Resource *)g_gfx.draw;
    if (FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, res, NULL, &g_gfx.draw_rtv)) ||
        FAILED(ID3D11Device_CreateUnorderedAccessView(g_gfx.dev, res, NULL, &uav))) return 0;
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gfx.draw_rtv, black);
    fcap_list_sink("bg_clear");
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 1, &g_gfx.draw_rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gfx.draw_rtv, red);
    fcap_draw_sink("\"k\":\"draw\"");
    fcap_list_sink("opaque");
    fcap_list_sink("punch_through");
    fcap_list_sink("modvol");
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(g_gfx.ctx, 0, NULL, NULL, 0, 1, &uav, NULL);
    for (int i = 0; i < 49; i++) fcap_draw_sink("\"k\":\"draw\"");
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 1, &g_gfx.draw_rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gfx.draw_rtv, green);
    fcap_list_sink("translucent");
    ID3D11UnorderedAccessView_Release(uav);
    return 1;
}

static int window(const char *dir, const u8 *ip)
{
    if (qa_export_option("--qa-export", dir) != 2 || qa_export_option("--qa-audio", NULL) != 1 ||
        qa_export_option("--qa-draws", NULL) != 1 || qa_export_option("--qa-pass-dump-frame", "2") != 2 ||
        qa_export_option("--qa-start-vblank", "60") != 2 || qa_export_option("--qa-vblanks", "2") != 2 ||
        !qa_export_begin(QA_DC, NULL, vram, 4096, ip)) return 1;
    for (int i = 1; i <= 62; i++) {
        if ((i > 60) != !!qa_audio_on || (i > 60) != !!fcap_draw_sink) return 1;
        s16 pcm[2] = {(s16)i, 0};
        if (qa_audio_on) qa_export_pcm(pcm, 1, 44100);
        if (!!fcap_list_sink != (i == 62)) return 1;
        if (fcap_list_sink) {
            if (!lists()) return 1;
        } else if (fcap_draw_sink) fcap_draw_sink("\"k\":\"draw\"");
        qa_export_vblank();
    }
    return 1; /* qa_export_vblank must have exited at T+2 */
}

/* Two frames laid out as xbp_qa_snapshot.c writes them (port/base/qa_snapshot_xbox.h), sealed by the real writer */
static int xbox(const char *arg)
{
    static const char meta[] = "{\"schema\":\"phangrade.qa_snapshot.v1\",\"console\":\"xbox\",\"tier\":2,"
                               "\"base_vblank\":60,\"frame_span\":2,\"rtc_seed\":946684801}";
    static u32 ram[3 + 1024] = {1, 0x1000, 4096, 0x3f800000};
    static const u32 fifo[] = {QA_XB_OP_NV097, 0x1D90, 0xFF00FF00, QA_XB_OP_NV097, 0x1D94, 0xF0,
                               QA_XB_OP_FRAME_END, 0, 0x03E00000, QA_XB_OP_RAM_PATCH, 0x1004, 4, 0x40000000,
                               QA_XB_OP_NV097, 0x17FC, 0, QA_XB_OP_FRAME_END, 1, 0x03E00000};
    QaXboxGpu0 gpu = {640, 480, 8, 2, 0x03E00000, 2560, 0x03F00000, 2560};
    QaSnapHeader h = {0};
    QaSnapshot *w;
    char *path;
    h.base_vblank = strtoul(arg, &path, 10);
    if (*path++ != ':') return 1;
    gpu.method_count = 3, gpu.frame_count = 2;
    h.console_id = QA_CON_XBOX, h.tier = QA_SNAP_TIER_GPUPACK, h.frame_span = 2;
    h.rtc_unix_sec = 946684801, h.chunk_count = 4;
    w = qa_snapshot_open(path, h);
    return !(w && qa_snapshot_add(w, "META", 0, meta, (u32)sizeof meta - 1) &&
             qa_snapshot_add(w, "GPU0", 0, &gpu, (u32)sizeof gpu) && qa_snapshot_add(w, "RAM0", 0, ram, (u32)sizeof ram) &&
             qa_snapshot_add(w, "FIFO", 0, fifo, (u32)sizeof fifo) && qa_snapshot_finish(w));
}

int main(int argc, char **argv)
{
    u8 ip[256] = {0};
    memcpy(ip + 64, "TEST      ", 10);
    if (argc != 3) return 1;
    if (!strcmp(argv[1], "window")) return window(argv[2], ip);
    if (!strcmp(argv[1], "xbox")) return xbox(argv[2]);
    if (!strcmp(argv[1], "partial")) {
        QaSnapHeader h = {0};
        h.console_id = QA_CON_DC;
        h.tier = QA_SNAP_TIER_MACHINE;
        h.chunk_count = 2;
        QaSnapshot *w = qa_snapshot_open(argv[2], h);
        if (!qa_snapshot_add(w, "META", 0, ip, 9)) return 1;
        return qa_snapshot_finish(w);
    }
    if (dc_snapshot_option("--qa-snapshot-frames", "61") != -1 ||
        dc_snapshot_option("--qa-snapshot-frames", "2") != 2 ||
        dc_snapshot_option("--qa-snapshot-tier", argv[1]) != 2 ||
        dc_snapshot_option("--qa-dump-snapshot", argv[2]) != 2 || !dc_snapshot_init(ip)) return 1;
    block[0x8044 / 4] = 0x00800005;
    block[0x80d0 / 4] = 0x100;
    if (!strcmp(argv[1], "machine")) {
        u8 *image = (u8 *)PORT_IMAGE_BASE;
        if (!VirtualAlloc((void *)GUEST_RAM_BASE, GUEST_RAM_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) ||
            !VirtualAlloc((void *)GUEST_P4_CCN, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return 1;
        memset(boot, 0x55, sizeof boot);
        memcpy(image, "\xe9\x11\x22\x33\x44\xeb\x01\x0f\x0b", 9);
        dc_snapshot_patch(PORT_IMAGE_BASE, 5);
        dc_snapshot_patch(PORT_IMAGE_BASE + 5, 2);
        dc_snapshot_patch(PORT_IMAGE_BASE + 7, 2);
        dc_snapshot_patch(PORT_IMAGE_BASE + 10, 5);
        memset(image + 10, 0x79, 5); /* overlay */
        image[15] = 42;
        dc_snapshot_spin(PORT_IMAGE_BASE + 16, PORT_IMAGE_BASE + 20);
        if (image[0] != 0xe9) return 1;
    } else {
        PvrPass pass = {0};
        pass.start[0] = (u32)(uintptr_t)command;
        pass.end[0] = pass.start[0] + 32;
        dc_snapshot_vblank(60);
        command[0] = 99;
        vram[0] = 3;
        pvr_snapshot_render(&pass, 1);
        block[0x8044 / 4] = 5;
        block[0x80d0 / 4] = 0x110;
        command[0] = 0;
        aram[0] = 41;
        dc_snapshot_before_mix();
        aram[0] = 42;
        dc_snapshot_vblank(61);
        vram[0] = 4;
        dc_snapshot_vblank(62);
    }
    return !dc_snapshot_done();
}
