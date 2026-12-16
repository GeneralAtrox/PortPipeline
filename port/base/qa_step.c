/* Frozen-clock QA stepping on the guest thread.
 * Nearest existing: port/base/scene_dump.c - exports one frame without input or rollback. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "qa_step.h"
#include "console.h"
#include "frame_capture.h"
#include "path_utf8.h"
#include "renderdoc_cap.h"
#include "scene_dump.h"
#include "save_state.h"
#include "session.h"

enum { W = 320, H = 240, RGB_W = 640, RGB_H = 480, RAM_MAX = 65536, ERROR_REPLY = -1,
       SKIP_TAIL = 2, GAPS = 8 }; /* --headless-skip-draw: the least blanks before a step's end still drawn; see below */
typedef struct Request {
    char verb[16];
    u32 frames, bytes;
    HostPad pad;
} Request;
typedef char qa_step_wire_format[sizeof(Request) == 32 ? 1 : -1]; /* the step wire format; any C mode (Saturn builds without /std:c11) */
static Request req;
static HANDLE channel;
static int connected, started, running; /* running: a step or advance is under way, to vertical blank until */
static u32 until;
static u32 span, blanks; /* the step's blanks asked for, and those seen: a kit whose vblank count is its presented frames
                            (Xbox, GameCube) ends a step by either, so a load that presents nothing cannot hold it open */
static int skip_draw, latch_on_blank;
static u32 ticks, drew_at, gap[GAPS], gaps; /* vertical blanks seen, and between the last draws asked about */
static char payload[515]; /* 64 watches, optional right stick and terminator */
static s8 sticks[HOST_PADS][2];
static u8 reply[RGB_W * RGB_H * 3];
typedef char qa_step_reply_size[sizeof reply >= RAM_MAX + W * H * 3 ? 1 : -1]; /* a step's RAM and picture */
static SaveStateIn *slot;
static SessionCursor cursor;
static u64 clock_at_slot;
static HostPad others[HOST_PADS]; /* players 2.. as the "pads" verb set them; held until it is sent again */
static u32 others_n, lite;       /* lite: PORT_CONSOLE_STATE_REPLAY console, no save states: step, read, shot, pads only */

int qa_no_capture_rgb(u8 *rgb, u32 w, u32 h) { (void)rgb, (void)w, (void)h; return 0; } /* a kit with BMP only */
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_console_capture_rgb=_qa_no_capture_rgb")
#else
#pragma comment(linker, "/alternatename:console_capture_rgb=qa_no_capture_rgb")
#endif

int qa_step_option(const char *arg, const char *value)
{
    static const char prefix[] = "\\\\.\\pipe\\pg_step_";
    if (!strcmp(arg, "--headless-skip-draw") && value) {
        skip_draw = value[0] == '1';
        return 2;
    }
    if (strcmp(arg, "--step-ipc")) return 0;
    if (channel || !value || strncmp(value, prefix, sizeof prefix - 1) || !value[sizeof prefix - 1])
        exit(2);
    latch_on_blank = !strcmp(port_console.id, "dreamcast");
    channel = CreateNamedPipeA(value, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                              1, 65536, 4096, 0, NULL);
    if (channel == INVALID_HANDLE_VALUE) exit(2);
    return 2;
}

/* Player 1 from the request, players 2.. from the "pads" verb; returns their connected bits (bit p: player p + 1). */
u32 qa_step_pads(HostPad *pad, u32 n, s8 right[][2])
{
    u32 mask = 0;
    if (!running || !n) return 0;
    u32 count = others_n + 1 < n ? others_n + 1 : n;
    memcpy(right, sticks, count * sizeof *sticks);
    pad[0] = req.pad;
    for (u32 p = 1; p <= others_n && p < n; p++) pad[p] = others[p - 1], mask |= 1u << p;
    return mask;
}

/* 1: nobody will see this blank's picture, so a kit may leave out the host's drawing of it (never anything the game can
 * see). A step's picture must be the game's newest, so its tail is drawn: twice the longest recent gap between the game's
 * draws, plus one. A fixed tail left a 20 fps scene's picture stale for good, because every step ended at the same phase.
 * Everything is drawn while a capture of any kind is armed. */
int qa_step_skip_draw(void)
{
    u32 tail = SKIP_TAIL;
    if (!skip_draw || !running || g_fcap_on || rdc_is_capturing() || scene_dump_pending()) return 0;
    if (ticks != drew_at) gap[gaps++ % GAPS] = ticks - drew_at, drew_at = ticks;
    for (int k = 0; k < GAPS; k++)
        if (2u * gap[k] + 1u > tail) tail = 2u * gap[k] + 1u;
    return (int)(until - port_vblank_count()) > (int)tail && (int)(span - blanks) > (int)tail;
}

static void transfer(void *data, u32 size, int sending)
{
    u8 *p = data;
    while (size) {
        DWORD n;
        BOOL ok = sending ? WriteFile(channel, p, size, &n, NULL) : ReadFile(channel, p, size, &n, NULL);
        if (!ok || !n) {
            CloseHandle(channel);
            save_state_free(slot);
            port_exit("step IPC disconnected", sending ? 1 : 0);
            exit(1);
        }
        size -= n;
        p += n;
    }
}

/* console_capture_bmp is the shared full-resolution, synchronous readback.
 * The diagnostic history is asynchronous and uses 16:9 thumbnails.
 * The file route serves a kit without console_capture_rgb. */
static int capture(u8 *rgb, long width, long height)
{
    if (console_capture_rgb(rgb, (u32)width, (u32)height)) return 1;
    wchar_t dir[MAX_PATH], wide[MAX_PATH];
    char path[MAX_PATH * 3]; /* UTF-8, as the CRT reads it: the ANSI calls garble a non-ASCII temp folder */
    BITMAPFILEHEADER file = {0};
    BITMAPINFOHEADER bmp = {0};
    FILE *f = NULL;
    DWORD n = GetTempPathW(MAX_PATH, dir);
    if (!n || n >= MAX_PATH || !GetTempFileNameW(dir, L"pgs", 0, wide) || !port_utf8(wide, path, sizeof path)) return 0;
    int ok = console_capture_bmp(path) && !fopen_s(&f, path, "rb") &&
             fread(&file, sizeof file, 1, f) && fread(&bmp, sizeof bmp, 1, f) &&
             file.bfType == 0x4d42 && bmp.biBitCount == 24 && !bmp.biCompression &&
             bmp.biWidth > 0 && bmp.biWidth <= 32768 && bmp.biHeight &&
             bmp.biHeight >= -32768 && bmp.biHeight <= 32768;
    if (ok) {
        long stride = (bmp.biWidth * 3 + 3) & ~3L;
        u8 *line = malloc((size_t)stride);
        long h = labs(bmp.biHeight);
        for (long y = 0; y < height && ok; ++y) {
            long row = y * h / height;
            if (bmp.biHeight > 0) row = h - row - 1;
            ok = line && !fseek(f, (long)file.bfOffBits + stride * row, SEEK_SET) &&
                 fread(line, (size_t)stride, 1, f) == 1;
            for (long x = 0; ok && x < width; ++x) {
                u8 *p = line + 3 * (x * bmp.biWidth / width);
                *rgb++ = p[2], *rgb++ = p[1], *rgb++ = p[0];
            }
        }
        free(line);
    }
    if (f) fclose(f);
    remove(path);
    return ok;
}

static int watches(int copy)
{
    u32 used = 0;
    if (req.bytes > 512 || req.bytes % 8) return ERROR_REPLY;
    for (u32 i = 0; i < req.bytes; i += 8) {
        u32 addr, n;
        memcpy(&addr, payload + i, 4);
        memcpy(&n, payload + i + 4, 4);
        if (!n || n > RAM_MAX - used || addr > UINT32_MAX - (n - 1)) return ERROR_REPLY;
        /* One byte a call: a kit hands a 2-, 4- or 8-byte span over as a host-order number
         * (Saturn, GameCube, Xbox 360), which would reverse the guest's bytes here. */
        for (u32 k = 0; k < n; k++) {
            const u8 *src = console_guest_ptr(addr + k, 1);
            if (!src) return ERROR_REPLY;
            if (copy) reply[used + k] = *src;
        }
        used += n;
    }
    return (int)used;
}

static int emit(void)
{
    u8 *data = NULL;
    u32 size = 0;
    char path[528], header[256];
    FILE *f = NULL;
    if (!lite && !save_state_encode(0, &data, &size)) return 0; /* a lite console's state is the recording */
    snprintf(path, sizeof path, "%s.state", payload);
    int ok = !data || (!fopen_s(&f, path, "wb") && fwrite(data, size, 1, f) == 1);
    free(data);
    if (f && fclose(f)) ok = 0;
    snprintf(path, sizeof path, "%s.ptrec", payload);
    snprintf(header, sizeof header, "%s\nvblank %u\n", port_console.version, port_vblank_count());
    return ok && session_write(path, header);
}

/* shot: the full-resolution picture as a 24-bit BMP at the UTF-8 path; the client converts it. */
static int shot(void)
{
    return console_capture_bmp(payload) ? 0 : ERROR_REPLY;
}

/* shot_rgb: the picture straight over the pipe; frames is width << 16 | height, 0 for 640x480. */
static int shot_rgb(void)
{
    u32 w = req.frames ? req.frames >> 16 : RGB_W, h = req.frames ? req.frames & 0xffff : RGB_H;
    if (!w || !h || w > RGB_W || h > RGB_H) return ERROR_REPLY;
    return capture(reply, (long)w, (long)h) ? (int)(w * h * 3) : ERROR_REPLY;
}

static int command(void)
{
    if (!strcmp(req.verb, "read_ram")) return watches(1);
    if (!strcmp(req.verb, "pads") || !strcmp(req.verb, "pads2")) {
        u32 stride = (u32)sizeof(HostPad) + (req.verb[4] ? 2u : 0u);
        if (req.bytes % stride || req.bytes / stride >= HOST_PADS) return ERROR_REPLY;
        others_n = req.bytes / stride;
        for (u32 i = 0; i < others_n; i++) {
            const char *p = payload + i * stride;
            memcpy(&others[i], p, sizeof(HostPad));
            if (req.verb[4]) memcpy(sticks[i + 1], p + sizeof(HostPad), 2);
            else memset(sticks[i + 1], 0, 2);
        }
        return 0;
    }
    if (!strcmp(req.verb, "shot_rgb")) return shot_rgb();
    if (!strcmp(req.verb, "shot")) return req.bytes && strlen(payload) == req.bytes ? shot() : ERROR_REPLY;
    int extended = !strcmp(req.verb, "step2") || !strcmp(req.verb, "advance2");
    if (extended || !strcmp(req.verb, "step") || !strcmp(req.verb, "advance")) {
        if (extended) {
            if (req.bytes < 2) return ERROR_REPLY;
            memcpy(sticks[0], payload, 2);
            req.bytes -= 2;
            memmove(payload, payload + 2, req.bytes);
        } else memset(sticks[0], 0, 2);
        if (!req.frames || req.frames > 3600 || watches(0) < 0) return ERROR_REPLY;
        until = port_vblank_count() + req.frames; /* vertical blanks, not presented frames: a load draws none */
        span = req.frames, blanks = 0;
        running = started = 1;
        return 0;
    }
    if (lite && (!strcmp(req.verb, "checkpoint") || !strcmp(req.verb, "backtrack") || !strcmp(req.verb, "load")))
        return ERROR_REPLY; /* this console's state is a replay from boot: nothing to save or load here */
    if (!strcmp(req.verb, "checkpoint")) {
        size_t bytes;
        SaveStateIn *in = save_state_snapshot(&bytes);
        if (!in) return ERROR_REPLY;
        save_state_free(slot);
        slot = in;
        session_cursor(&cursor);
        clock_at_slot = *host_virt_ptr();
        return 0;
    }
    if (!strcmp(req.verb, "backtrack")) {
        if (!slot || !save_state_apply(slot)) return ERROR_REPLY;
        session_truncate(&cursor);
        host_virt_restore(clock_at_slot);
        return 0;
    }
    if (!req.bytes || strlen(payload) != req.bytes) return ERROR_REPLY;
    if (!strcmp(req.verb, "load") && !started && !slot) {
        const char *why = NULL;
        SaveStateIn *in = save_state_open(payload, &why);
        int ok = in && save_state_apply(in);
        save_state_free(in);
        return ok ? 0 : ERROR_REPLY;
    }
    if (!strcmp(req.verb, "emit")) return emit() ? 0 : ERROR_REPLY;
    return ERROR_REPLY;
}

static void answer(int length)
{
    u32 header[] = {(u32)length, port_vblank_count()};
    transfer(header, sizeof header, 1);
    if (length > 0) transfer(reply, (u32)length, 1);
}

/* The step has reached its vertical blank: its reply, then the commands up to the next step. */
static void serve(int finished)
{
    if (finished) {
        int n = watches(1);
        if (n >= 0 && req.verb[0] == 's') n = capture(reply + n, W, H) ? n + W * H * 3 : ERROR_REPLY; /* step, not advance */
        running = 0;
        answer(n);
    }
    for (;;) {
        transfer(&req, sizeof req, 0);
        if (req.bytes >= sizeof payload || !memchr(req.verb, 0, sizeof req.verb)) exit(2);
        transfer(payload, req.bytes, 0);
        payload[req.bytes] = 0;
        int n = command();
        if (running) return;
        answer(n);
    }
}

static void poll_step(void)
{
    if (!connected) {
        PortView view = {0}; /* a CPU-drawn console fills no interp field */
        console_view(&view);
        lite = (port_console.flags & (PORT_CONSOLE_STATE_REPLAY | PORT_CONSOLE_STEP_LITE)) != 0;
        int clocked = host_fixed_clock() || (lite && (port_console.flags & PORT_CONSOLE_STEP_REAL_CLOCK));
        if (!view.headless || !clocked || view.interp || session_replaying() ||
            (!lite && !save_state_has_provider()) || (!lite && !(port_console.flags & PORT_CONSOLE_STEP_SAFE)))
            port_exit("step IPC requires headless fixed-clock ticks and native state support", 2);
        SessionCursor now;
        session_cursor(&now);
        if (now.full && !lite) port_exit("step IPC requires --record on (emit writes the recording)", 2);
        if (!ConnectNamedPipe(channel, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) exit(2);
        connected = 1;
        serve(0);
        return;
    }
    if (running && (int)(port_vblank_count() - until) >= 0) serve(1);
}

/* Dreamcast can present after the game already polled Maple at V. Even the initial freeze must
 * precede the first poll at V, or a route starting at the reported V presses one blank too soon. */
void qa_step_poll(void)
{
    if (channel && !latch_on_blank && !port_extra_drawing()) poll_step();
}

/* A lite console's step also ends in the vertical blank that reaches it, frame or not: a game that waits for a held
 * button to be let go draws nothing meanwhile (Dynamite Cop's mission load waits for START's release), so a step
 * counted only at presented frames never ended and the client never sent the release. */
void qa_step_vblank(void)
{
    if (port_extra_drawing()) return;
    ticks++;
    if (latch_on_blank) {
        poll_step(); /* host.c has counted V, before Maple DMA and the guest's interrupt handler */
        return;
    }
    if (!lite || !running) return;
    if (++blanks < span && (int)(port_vblank_count() - until) < 0) return;
    serve(1);
}
