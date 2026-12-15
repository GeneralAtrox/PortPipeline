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
#include "path_utf8.h"
#include "save_state.h"
#include "session.h"

enum { W = 320, H = 240, RAM_MAX = 65536, ERROR_REPLY = -1 };
typedef struct Request {
    char verb[16];
    u32 frames, bytes;
    HostPad pad;
} Request;
typedef char qa_step_wire_format[sizeof(Request) == 32 ? 1 : -1]; /* the step wire format; any C mode (Saturn builds without /std:c11) */
static Request req;
static HANDLE channel;
static int connected, started;
static u32 remaining;
static char payload[513];
static u8 reply[RAM_MAX + W * H * 3];
static SaveStateIn *slot;
static SessionCursor cursor;
static u64 clock_at_slot;

int qa_step_option(const char *arg, const char *value)
{
    static const char prefix[] = "\\\\.\\pipe\\pg_step_";
    if (strcmp(arg, "--step-ipc")) return 0;
    if (channel || !value || strncmp(value, prefix, sizeof prefix - 1) || !value[sizeof prefix - 1])
        exit(2);
    channel = CreateNamedPipeA(value, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                              1, 65536, 4096, 0, NULL);
    if (channel == INVALID_HANDLE_VALUE) exit(2);
    return 2;
}

void qa_step_pad(HostPad *pad)
{
    if (remaining) *pad = req.pad;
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
 * The diagnostic history is asynchronous and uses 16:9 thumbnails. */
static int capture(u8 *rgb)
{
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
        for (long y = 0; y < H && ok; ++y) {
            long row = y * h / H;
            if (bmp.biHeight > 0) row = h - row - 1;
            ok = line && !fseek(f, (long)file.bfOffBits + stride * row, SEEK_SET) &&
                 fread(line, (size_t)stride, 1, f) == 1;
            for (long x = 0; ok && x < W; ++x) {
                u8 *p = line + 3 * (x * bmp.biWidth / W);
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
    if (req.bytes % 8) return ERROR_REPLY;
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
    u8 *data;
    u32 size;
    char path[528], header[256];
    FILE *f = NULL;
    if (!save_state_encode(0, &data, &size)) return 0;
    snprintf(path, sizeof path, "%s.state", payload);
    int ok = !fopen_s(&f, path, "wb") && fwrite(data, size, 1, f) == 1;
    free(data);
    if (f && fclose(f)) ok = 0;
    snprintf(path, sizeof path, "%s.ptrec", payload);
    snprintf(header, sizeof header, "%s\nvblank %u\n", port_console.version, port_vblank_count());
    return ok && session_write(path, header);
}

static int command(void)
{
    if (!strcmp(req.verb, "read_ram")) return watches(1);
    if (!strcmp(req.verb, "step") || !strcmp(req.verb, "advance")) {
        if (!req.frames || req.frames > 3600 || watches(0) < 0) return ERROR_REPLY;
        remaining = req.frames;
        started = 1;
        return 0;
    }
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

void qa_step_poll(void)
{
    if (!channel || port_extra_drawing()) return;
    if (!connected) {
        PortView view;
        console_view(&view);
        if (!view.headless || !host_fixed_clock() || view.interp || session_replaying() ||
            !save_state_has_provider() || (port_console.flags & PORT_CONSOLE_STATE_REPLAY) ||
            !(port_console.flags & PORT_CONSOLE_STEP_SAFE))
            port_exit("step IPC requires headless fixed-clock ticks and native state support", 2);
        SessionCursor now;
        session_cursor(&now);
        if (now.full) port_exit("step IPC requires --record on (emit writes the recording)", 2);
        if (!ConnectNamedPipe(channel, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) exit(2);
        connected = 1;
    }
    if (remaining) {
        if (--remaining) return;
        int n = watches(1);
        if (n >= 0 && req.verb[0] == 's') n = capture(reply + n) ? n + W * H * 3 : ERROR_REPLY; /* step, not advance */
        answer(n);
    }
    for (;;) {
        transfer(&req, sizeof req, 0);
        if (req.bytes >= sizeof payload || !memchr(req.verb, 0, sizeof req.verb)) exit(2);
        transfer(payload, req.bytes, 0);
        payload[req.bytes] = 0;
        int n = command();
        if (remaining) return;
        answer(n);
    }
}
