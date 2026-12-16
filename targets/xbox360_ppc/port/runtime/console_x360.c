/* The Xbox 360 kit's side of the port base (base/console.h): the identity, guest memory for the scene dump, the pad as the
 * game reads it and the few hooks the base calls into the machine through. The rest of the machine is the other xb_*.c files.
 *
 * Nearest existing: saturn/console_sat.c (the same interface for a console with a CPU frame; this one draws into g_gfx's frame
 * target itself). */
#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xb.h"
#include "console.h"
#include "region_guard.h"
#include "xb_display.h"
#include "game_log.h"
#include "host.h"
#include "scene_json.h"
#include "scene_dump.h"
#include "scene_host.h"
#include "present.h"
#include <d3d10.h>
#include "xb_game.h"

/* A replay's time limit at 2 frames a second: Too Human ran 12653 frames in 900 s headless on a test laptop (14 a second), but only 2 to 4 a second in its first
 * 90 s while it loads, and the limit is only a guard against a hang: --stop-at ends the run at its frame */
/* No fixed-clock replay yet. The fixed clock moves a microsecond on every look at the time base from any guest thread, and Too Human runs some thirty
 * guest threads on host threads. In a dump's replay on it, the render thread's loader started the movie player 39 times in frame 2 until guest
 * memory ran out (likely its time-outs passing at once; not proven). A dump replays on the real clock instead and says so */
const PortConsole port_console = {"xbox360", "Xbox 360", XB_GAME_NAME, "xbox360 kit 1", 1280u, 720u, 60u, PORT_CONSOLE_FCAP | PORT_CONSOLE_SPEED | PORT_CONSOLE_STEP_LITE | PORT_CONSOLE_STEP_REAL_CLOCK, 2u,
                                  "its guest threads run on the host's threads, so the fixed clock does not give the same run (on it the movie player "
                                  "started over and over in frame 2 until guest memory ran out)"};

/* ---- run state ---- */
/* Only IPC counts blanks without a Swap. The presenter and the fallback clock hold gfx_lock. */
static volatile LONG step_vb = -1;
u32 port_vblank_count(void) { return step_vb < 0 ? xb_frame_number() : (u32)step_vb; }
static int step_picture;
void xb_step_blank(int shown)
{
    if (shown && !step_picture) {
        /* The clock may read the last picture while the game draws the next one. */
        ID3D10Multithread *mt = NULL;
        if (!g_gfx.ctx || FAILED(ID3D11DeviceContext_QueryInterface(g_gfx.ctx, &IID_ID3D10Multithread, (void **)&mt)))
            port_exit("no multithreaded step capture", 2);
        ID3D10Multithread_SetMultithreadProtected(mt, TRUE);
        ID3D10Multithread_Release(mt);
        step_picture = 1;
    }
    InterlockedIncrement(&step_vb);
}
int port_extra_drawing(void) { return 0; }

/* ---- the scene dump: guest memory is big-endian, so a scalar is handed over byte-reversed ---- */
const u8 *console_guest_ptr(u32 addr, u32 size)
{
    static u8 scratch[8][16]; /* the dump holds a few pointers at once */
    static unsigned next;
    MEMORY_BASIC_INFORMATION mi;
    const u8 *p;
    if (!size || addr + size < addr) return NULL;
    p = tc_base + addr;
    if (!VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT || p + size > (const u8 *)mi.BaseAddress + mi.RegionSize) return NULL;
    if (size != 2 && size != 4 && size != 8) return p;
    {
        u8 *out = scratch[next++ & 7];
        for (u32 i = 0; i < size; i++) out[i] = p[size - 1 - i];
        return out;
    }
}

void console_scene_extra(struct Json *j)
{
    json_f(j, ",\n    \"frame\": {\"number\": %u, \"draws\": %u, \"draws_since_start\": %u}", xb_frame_number(), xb_gpu_draw_count(1), xb_gpu_draw_count(0));
}

void console_replay_args(struct Json *j, int after)
{
    if (after) return;
    scene_carry(j, "--image", 1);
    scene_carry(j, "--entry", 0);
    /* Match xb_file.c's mount precedence. The launcher sets XB_GAME_DIR
     * only in its own process tree. A pasted replay runs outside it. */
    const char *dir = getenv("XB_GAME_DIR");
    if (!dir) dir = host_arg("--game-dir");
    if (dir && *dir) {
        char full[1024];
        scene_full_path(dir, full, sizeof full);
        size_t n = strlen(full);
        json_f(j, " --game-dir \"%s%s\"", full, n && full[n - 1] == '\\' ? "\\" : "");
    }
    if (xb_display.aspect) {
        if (host_arg("--aspect")) scene_carry(j, "--aspect", 0);
        else json_put(j, " --aspect auto");
    }
    if (xb_display.multiple) json_f(j, " --internal-res %ux", xb_display.multiple);
    else if (xb_display.width) json_f(j, " --internal-res %ux%u", xb_display.width, xb_display.height);
}

int console_capture_bmp(const char *path) { return (step_vb < 0 || step_picture) && xb_gpu_capture(path); }
int console_capture_rgb(u8 *rgb, u32 w, u32 h) {
    if (step_vb >= 0 && !step_picture) { memset(rgb, 0, 3u * w * h); return 1; }
    return gfx_capture_rgb(rgb, w, h);
}

void console_view(PortView *v)
{
    memset(v, 0, sizeof *v);
    v->headless = g_gfx.headless;
    v->warp = g_gfx.warp;
    v->out_w = g_gfx.out_w;
    v->out_h = g_gfx.out_h;
    v->frame_w = g_gfx.frame_w;
    v->frame_h = g_gfx.frame_h;
    v->presented_fps = (float)gfx_presented_fps();
}

void console_watch(u32 word, u32 tick)
{
    (void)word;
    (void)tick;
}

/* --poke-ram and --qa-ram: one byte of committed, writable guest memory (0: the address is not that) */
int console_poke(u32 addr, u8 value)
{
    MEMORY_BASIC_INFORMATION mi;
    u8 *p = tc_base + addr;
    if (!VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & PAGE_GUARD) ||
        !(mi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return 0;
    *p = value;
    return 1;
}

/* ---- the answer-key emulator: none ---- */
int console_lockstep_pad(HostPad *pad)
{
    (void)pad;
    return 0;
}
s32 console_lockstep_timer(s32 live) { return live; }
int console_lockstep_time(HostTime *t)
{
    (void)t;
    return 0;
}

/* ---- Display choices use the shared menu and settings file ---- */
const PortMenuItem *console_menu_extra(unsigned *count)
{
    return xb_display_menu(count);
}

/* ---- input: the XInput pad the game reads, sampled once a frame on the thread that pumps the window (the game's own polling
 * thread reads the sample). Every button of the pad and both sticks are actions the player can assign ---- */
void console_pads_changed(void) {}

enum { XI_UP = 0x1, XI_DOWN = 0x2, XI_LEFT = 0x4, XI_RIGHT = 0x8, XI_START = 0x10, XI_BACK = 0x20, XI_L3 = 0x40, XI_R3 = 0x80,
       XI_LB = 0x100, XI_RB = 0x200, XI_A = 0x1000, XI_B = 0x2000, XI_X = 0x4000, XI_Y = 0x8000 };
enum { ACT_BUTTONS = 14, ACT_LT = ACT_BUTTONS, ACT_RT, ACT_RSUP, ACT_RSDOWN, ACT_RSLEFT, ACT_RSRIGHT };
static const u16 k_xinput[ACT_BUTTONS] = {XI_A, XI_B, XI_X, XI_Y, XI_START, XI_BACK, XI_UP, XI_DOWN, XI_LEFT, XI_RIGHT, XI_LB, XI_RB, XI_L3, XI_R3};
static const PortAction k_actions[] = {{"A", "A"},       {"B", "B"},         {"X", "X"},       {"Y", "Y"},
                                       {"START", "START"}, {"BACK", "BACK"},   {"UP", "UP"},     {"DOWN", "DOWN"},
                                       {"LEFT", "LEFT"}, {"RIGHT", "RIGHT"}, {"LB", "LB"},     {"RB", "RB"},
                                       {"L3", "L3"},     {"R3", "R3"},       {"LT", "LT"},     {"RT", "RT"},
                                       {"RSUP", "RSUP"}, {"RSDOWN", "RSDOWN"}, {"RSLEFT", "RSLEFT"}, {"RSRIGHT", "RSRIGHT"}};

const PortAction *console_actions(unsigned *count)
{
    *count = (unsigned)(sizeof k_actions / sizeof k_actions[0]);
    return k_actions;
}

static struct { HostPad pad; u32 held; s8 rx, ry; } s_pads[HOST_PADS];   /* rx, ry: the analog right stick (host_pad_right_stick) */
static u32 s_pads_there = 1u;

void xb_pads_poll(void)
{
    HostPad pad[HOST_PADS];
    u32 there = host_pads_read(pad) | 1u;
    if (xb_padlog_on()) {   /* XB_PADLOG_HOLD (xb_call.c): host buttons held on player 1, through the player's assignments */
        static u32 hold = ~0u, from, to;
        static int sx, sy;
        u32 v = xb_frame_number();
        if (hold == ~0u) {   /* XB_PADLOG_STICK=X,Y@FROM-TO: player 1's left stick (HostPad: -128..127, y down) over those vertical blanks */
            const char *e = getenv("XB_PADLOG_STICK");
            hold = getenv("XB_PADLOG_HOLD") ? (u32)strtoul(getenv("XB_PADLOG_HOLD"), NULL, 16) : 0u;
            if (e && sscanf_s(e, "%d,%d@%u-%u", &sx, &sy, &from, &to) == 4)
                port_log("padlog: left stick %d,%d over vertical blanks %u-%u\n", sx, sy, from, to);
            else from = 1, to = 0;
        }
        if (v >= from && v <= to) pad[0].x = (s8)sx, pad[0].y = (s8)sy;
        if (hold) {
            pad[0].buttons |= hold;
            input_binds_apply(pad);
        }
    }
    for (unsigned p = 0; p < HOST_PADS; p++) {
        /* The D-pad bits come from the real D-pad (and a key or script, which presses it) only. The base also counts the left stick past
         * half as a held direction; given to the game as wButtons that is a D-pad press, and Too Human binds D-pad Up and Down to the camera
         * style (TH1Input.ini, handlers 82632bb0 and 82632c58), so walking changed the camera. The stick still reaches the game whole, as lx
         * and ly (401) and as left-stick keys (408) */
        HostPad b = pad[p];
        s_pads[p].pad = pad[p];
        host_pad_right_stick(p, &s_pads[p].rx, &s_pads[p].ry);   /* taken here, with the pad: the game's threads read the sample */
        b.x = b.y = 0;
        s_pads[p].held = host_actions(&b);
    }
    s_pads_there = there;
}

/* A host stick axis (-128..127, as HostPad) as XInput's (-32768..32767): -128 is -32768 and 127 is 32767, as a pad's full throw reads. up turns
 * the base's y (negative up) into XInput's (positive up): the negation is clamped, since -(-32768) does not fit an s16 and wrapped back to
 * -32768, so full up reached the game as full down (the left stick's down key, 5821, while up was held: the player ran the wrong way) */
static s16 stick_of(int v, int up)
{
    int s = v < 0 ? v * 256 : (v * 32767 + 63) / 127;
    if (up) s = -s;
    return (s16)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
}

/* One right-stick axis: the analog stick, or at rest the digital RS actions (a key or button the player assigned them to) all the way */
static s16 rstick_of(int analog, int up, u32 held, unsigned neg, unsigned pos)
{
    if (analog) return stick_of(analog, up);
    return (s16)((held >> pos & 1u ? 32767 : 0) - (held >> neg & 1u ? 32767 : 0));
}

int xb_pad_state(u32 user, XbPadState *out)
{
    u32 held;
    const HostPad *pad;
    if (user == 0 && xb_flow_auto_set() && !(s_pads_there & 1u)) {   /* XB_AUTO_A (the front-end check): a pad that only presses A (or XB_AUTO_BUTTONS) */
        memset(out, 0, sizeof *out);
        out->buttons = (u16)xb_flow_auto_a();
        return 1;
    }
    if (user >= HOST_PADS || !(s_pads_there >> user & 1u)) return 0;
    pad = &s_pads[user].pad;
    held = s_pads[user].held;
    out->host_x = pad->x;
    out->host_y = pad->y;
    out->host_rx = s_pads[user].rx;
    out->host_ry = s_pads[user].ry;
    out->host_lt = pad->l;
    out->host_rt = pad->r;
    out->buttons = 0;
    for (unsigned i = 0; i < ACT_BUTTONS; i++)
        if (held >> i & 1u) out->buttons |= k_xinput[i];
    out->lt = held >> ACT_LT & 1u ? (out->host_lt ? out->host_lt : 255u) : 0u; /* analog when the host trigger is held */
    out->rt = held >> ACT_RT & 1u ? (out->host_rt ? out->host_rt : 255u) : 0u;
    out->lx = stick_of(out->host_x, 0);
    out->ly = stick_of(out->host_y, 1); /* HostPad: negative is up; XInput: positive is up */
    out->rx = rstick_of(out->host_rx, 0, held, ACT_RSLEFT, ACT_RSRIGHT);
    out->ry = rstick_of(out->host_ry, 1, held, ACT_RSDOWN, ACT_RSUP);
    if (user == 0) out->buttons |= (u16)xb_flow_auto_a();
    return 1;
}

static int trigger_change(u8 *last, u8 value)
{
    int before = *last;
    if (value == before) return 0;
    if ((value > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) == (before > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) &&
        value != 0 && value != 255 && abs(value - before) < 64) return 0;
    *last = value;
    return 1;
}

void xb_pad_log(u32 user, const XbPadState *pad)
{
    static SRWLOCK lock = SRWLOCK_INIT;   /* import 401 can run on different guest threads */
    static u32 buttons = ~0u;
    static struct {
        GameLogStick host_left, host_right, left, right;
        u8 host_lt, host_rt, lt, rt;
    } last[HOST_PADS];
    int trace = xb_padlog_on();
    if (!trace && !game_log_on()) return;
    AcquireSRWLockExclusive(&lock);
    if (trace && user == 0 && pad->buttons != buttons) {
        buttons = pad->buttons;
        port_log("padlog: 401 wButtons %04x (vertical blank %u)\n", buttons, xb_frame_number());
    }
    /* Update each baseline even when another axis already triggered a line. Report the inputs used by 401 together. */
    int changed = game_log_stick_change(&last[user].host_left, pad->host_x, pad->host_y, GAME_LOG_PAD_DEADZONE, 128) != NULL;
    changed |= game_log_stick_change(&last[user].host_right, pad->host_rx, pad->host_ry, GAME_LOG_PAD_DEADZONE, 128) != NULL;
    changed |= game_log_stick_change(&last[user].left, pad->lx, pad->ly, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, 32768) != NULL;
    changed |= game_log_stick_change(&last[user].right, pad->rx, pad->ry, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE, 32768) != NULL;
    changed |= trigger_change(&last[user].host_lt, pad->host_lt);
    changed |= trigger_change(&last[user].host_rt, pad->host_rt);
    changed |= trigger_change(&last[user].lt, pad->lt);
    changed |= trigger_change(&last[user].rt, pad->rt);
    if (changed)
        port_log("padlog: 401 P%u host left=(%d,%d) right=(%d,%d) triggers=(%u,%u) -> "
                 "XInput left=(%d,%d) right=(%d,%d) triggers=(%u,%u) (vertical blank %u)\n",
                 user + 1, pad->host_x, pad->host_y, pad->host_rx, pad->host_ry, pad->host_lt, pad->host_rt,
                 pad->lx, pad->ly, pad->rx, pad->ry, pad->lt, pad->rt, xb_frame_number());
    ReleaseSRWLockExclusive(&lock);
}

extern const char xb_expected_sha256[];
extern const u32 xb_expected_entry, xb_expected_title, xb_expected_media;

static int verify_xex(const char *image)
{
    /* Match the game's mount precedence in xb_file.c. With no mount use
     * catalog_inputs.py's workspace layout, next to image.bin. */
    char path[2048], detected[128], supported[128];
    const char *dir = getenv("XB_GAME_DIR");
    if (!dir) dir = host_arg("--game-dir");
    int len;
    if (dir && *dir) len = snprintf(path, sizeof path, "%s\\default.xex", dir);
    else {
        const char *leaf = image + strlen(image);
        while (leaf > image && leaf[-1] != '\\' && leaf[-1] != '/') --leaf;
        len = snprintf(path, sizeof path, "%.*sdefault.xex", (int)(leaf-image), image);
    }
    if (len < 0 || (size_t)len >= sizeof path) return port_media_fail(4, "The path to default.xex is too long.");
    FILE *f = port_fopen(path, "rb");
    if (!f) return port_media_fail(4, "Cannot open %s.", path);
    u8 head[24];
    int ok = fread(head, 1, sizeof head, f) == sizeof head;
    u32 size = ok ? (u32)head[8]<<24 | (u32)head[9]<<16 | (u32)head[10]<<8 | head[11] : 0;
    u8 *data = NULL;
    if (ok && !memcmp(head, "XEX2", 4) && size >= sizeof head && size <= 16u*1024u*1024u) {
        data = malloc(size);
        if (data) {
            memcpy(data, head, sizeof head);
            ok = fread(data + sizeof head, 1, size - sizeof head, f) == size - sizeof head;
        } else ok = 0;
    }
    fclose(f);
    if (!ok) {
        free(data);
        return port_media_fail(4, "Cannot read the outer XEX header from %s.", path);
    }
    u32 title, media;
    int valid = port_desc_xex2(data, size, detected, sizeof detected, &title, &media);
    free(data);
    if (valid && title == xb_expected_title && media == xb_expected_media) return 0;
    snprintf(supported, sizeof supported, "XEX2 title %08X, media %08X", xb_expected_title, xb_expected_media);
    return port_media_mismatch(detected, supported);
}

int xb_verify_media(const char *image, u32 entry, void **guard)
{
    if (!image) return port_media_fail(4, "No Xbox 360 image.bin was supplied.");
    if (entry != xb_expected_entry)
        return port_media_fail(5, "Entry %08X does not match %s's entry %08X.", entry, XB_GAME_NAME, xb_expected_entry);
    HANDLE f = port_create_file(image, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return port_media_fail(4, "Cannot open %s.", image);
    LARGE_INTEGER length;
    char hash[65];
    int code;
    HANDLE mapping = GetFileSizeEx(f, &length) && length.QuadPart > 0 && length.QuadPart <= 0x7e000000 ?
                     CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL) : NULL;
    const void *bytes = mapping ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (!bytes) code = port_media_fail(4, "Cannot read Xbox 360 image %s.", image);
    else if (!port_sha256_hex(bytes, (size_t)length.QuadPart, hash)) code = port_media_fail(1, "Cannot hash %s.", image);
    else if (strcmp(hash, xb_expected_sha256))
        code = port_media_fail(5, "Image SHA-256 %.16s... does not match %s's %.16s...", hash, XB_GAME_NAME, xb_expected_sha256);
    else code = verify_xex(image);
    if (bytes) UnmapViewOfFile(bytes);
    if (mapping) CloseHandle(mapping);
    if (code) CloseHandle(f);
    else *guard = f;
    return code;
}

int console_install(const char *image, const char *work, const char *assets) /* the disc copy (install.c) */
{
    (void)image;
    (void)work;
    (void)assets;
    return -1;
}

int console_check_image(const char *image)
{
    HANDLE guard;
    int code = xb_verify_media(image, xb_expected_entry, &guard);
    if (!code) CloseHandle(guard);
    return code;
}

/* ---- the presenter's hooks: xb_gpu.c draws into g_gfx's frame target. The display add-on selects the scene shape. ---- */
int console_present_option(const char *arg, const char *value)
{
    (void)arg;
    (void)value;
    return 0;
}
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void) {}
int console_widens(void) { return 1; }
void extra_set_interp(int on) { (void)on; }
int extra_interp(void) { return 0; }
void extra_set_fps(unsigned fps) { (void)fps; }
unsigned extra_fps(void) { return 0; }
