/* Dolphin v6 FifoLog at VI boundaries. Nearest existing: gc_dff_export.py
 * converts an offline, single-XFB pack. Here the decoder inlines CALL_DL and
 * records each MEM1 change before the command that consumed it. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_fcap.h"
#include "qa_snapshot.h"

#define PAGE 4096u
#define RING 65536u
#define LIMIT (1u << 30)
#pragma pack(push, 1)
typedef struct { u64 offset; u32 count; } Block;
typedef struct {
    u32 magic, version, minimum;
    Block bp, cp, xf, regs, frames;
    u32 flags;
    Block tmem;
    u32 mem1, mem2;
    char game[8], reserved[24];
} Header;
typedef struct {
    Block fifo;
    u32 base, end;
    Block updates;
    u8 reserved[32];
} Frame;
typedef struct { u32 pos, addr; u64 offset; u32 size, type; } Update;
#pragma pack(pop)
typedef char DffV6Sizes[sizeof(Header) == 128 && sizeof(Frame) == 64 && sizeof(Update) == 24 ? 1 : -1];

int gc_snapshot_on, gc_snapshot_pending;
static const char *path;
static u32 base, span = 1, vb, index, command;
static QaSnapshot *writer;
static FILE *stream;
static __int64 start;
static Frame frames[60];
/* A VI can fall anywhere between XFB copies. Keep the last completed
 * interval separate from the one being assembled, including its initial
 * registers and the page versions read by that interval. */
typedef struct Change { Update row; u8 bytes[PAGE]; } Change;
typedef struct {
    u8 *fifo;
    u32 size, allocated;
    Change *changes;
    u32 count, capacity;
    u8 initial[sizeof g_gx.bp + sizeof g_gx.cp + sizeof g_gx.xf + GX_TMEM_SIZE];
} Interval;
static Interval intervals[2], *current = intervals, *display;
static u8 *shadow, seen[GC_MEM1_SIZE / PAGE], used[GC_MEM1_SIZE / PAGE];
static int failed;

int gc_snapshot_option(const char *key, const char *value)
{
    int emit = !strcmp(key, "--qa-emit-snapshot");
    if (!emit && strcmp(key, "--qa-snapshot-frames")) return 0;
    if (!value || *value < '0' || *value > '9') return -1;
    char *end;
    errno = 0;
    u32 n = strtoul(value, &end, 10);
    if (errno) return -1;
    if (emit) {
        if (path || *end != ':' || !end[1]) return -1;
        base = n;
        path = end + 1;
    } else {
        if (*end || !n || n > _countof(frames)) return -1;
        span = n;
    }
    return 2;
}

static u64 written;
static void put(const void *p, u32 n)
{
    if (failed) return;
    if (written + n > LIMIT || fwrite(p, 1, n, stream) != n) failed = 1;
    else written += n;
}

int gc_snapshot_close(void)
{
    if (writer) qa_snapshot_abort(writer);
    writer = NULL;
    for (unsigned i = 0; i < 2; i++) {
        free(intervals[i].changes);
        free(intervals[i].fifo);
        intervals[i].changes = NULL;
        intervals[i].fifo = NULL;
    }
    free(shadow);
    shadow = NULL;
    gc_snapshot_on = 0;
    return !gc_snapshot_pending && !failed;
}

static int begin(void)
{
    char meta[320];
    Header h = {0};
    QaSnapHeader snap = {0};
    if (strlen(gc_game_id) == 6 &&
        strspn(gc_game_id, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") == 6)
        memcpy(h.game, gc_game_id, 6);
    snap.console_id = QA_CON_GC;
    snap.tier = QA_SNAP_TIER_GPUPACK;
    snap.base_vblank = base;
    snap.frame_span = span;
    snap.chunk_count = 2;
    snap.rtc_unix_sec = 946684800;
    int len = snprintf(meta, sizeof meta, "{\"schema\":\"phangrade.qa_snapshot.v1\",\"tier\":2,"
        "\"console\":\"gamecube_ppc\",\"game_id\":\"%s\",\"base_vblank\":%u,"
        "\"frame_span\":%u,\"rtc_seed\":%llu}", h.game, base, span, snap.rtc_unix_sec);
    writer = qa_snapshot_open(path, snap);
    if (!writer || !qa_snapshot_add(writer, "META", 0, meta, (u32)len)) return 0;
    stream = qa_snapshot_begin(writer, "FIFO", 0);
    if (!stream) return 0;
    start = _ftelli64(stream);
    if (start < 0) return 0;
    h.magic = 0x0d01f1f0;
    h.version = h.minimum = 6;
    h.mem1 = GC_MEM1_SIZE;
    h.mem2 = 0x4000000;
    h.frames = (Block){sizeof h, span};
    h.bp = (Block){sizeof h + span * sizeof(Frame), 256};
    h.cp = (Block){h.bp.offset + sizeof g_gx.bp, 256};
    h.xf = (Block){h.cp.offset + sizeof g_gx.cp, 4096};
    h.regs = (Block){h.xf.offset + 4096 * 4, 88};
    h.tmem = (Block){h.xf.offset + sizeof g_gx.xf, GX_TMEM_SIZE};
    put(&h, sizeof h);
    put(frames, span * sizeof(Frame));
    put(display->initial, sizeof display->initial);
    return !failed;
}

static void append(const void *data, u32 n)
{
    if (failed) return;
    if (n > LIMIT - current->size) { failed = 1; return; }
    u32 end = current->size + n;
    if (end > current->allocated) {
        u32 cap = current->allocated ? current->allocated : PAGE;
        while (cap < end) cap *= 2;
        u8 *buf = realloc(current->fifo, cap);
        if (!buf) { failed = 1; return; }
        current->fifo = buf;
        current->allocated = cap;
    }
    memcpy(current->fifo + current->size, data, n);
    current->size = end;
}

static void start_interval(void)
{
    u8 *dst = current->initial;
    memcpy(dst, g_gx.bp, sizeof g_gx.bp); dst += sizeof g_gx.bp;
    memcpy(dst, g_gx.cp, sizeof g_gx.cp); dst += sizeof g_gx.cp;
    memcpy(dst, g_gx.xf, sizeof g_gx.xf); dst += sizeof g_gx.xf;
    memcpy(dst, gx_tmem(0), GX_TMEM_SIZE);
    /* A BP image has only one of each pair of TEV colour registers. */
    for (u32 i = 0; i < 8; ++i) {
        for (u32 k = 0; k < 2; ++k) {
            u32 v = k ? g_gx.tev_kon[i] | 0x800000u : g_gx.tev_reg[i];
            u8 bp[] = {GX_LOAD_BP, (u8)(0xe0 + i), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
            append(bp, sizeof bp);
        }
    }
}

int gc_snapshot_init(void)
{
    if (!path) return 1;
    if (base > UINT32_MAX - span) return 0;
    shadow = malloc(GC_MEM1_SIZE);
    if (!shadow) return 0;
    gc_snapshot_pending = gc_snapshot_on = 1;
    return 1;
}

void gc_snapshot_cmd(const u8 *p, u32 n)
{
    if (!current->size) start_interval();
    command = current->size;
    if (*p != GX_LOAD_XF || n <= 69) {
        append(p, n);
        if (*p == GX_LOAD_BP && p[1] == 0x52) {
            u32 mask = g_gx.bp[0xfe];
            u32 ctl = mask && !(mask & 0x4000u) ? g_gx.bp[0x52] : (u32)p[3] << 8;
            if (ctl & 0x4000u) {
                display = current;
                current = display == intervals ? intervals + 1 : intervals;
                current->count = current->size = command = 0;
                memset(seen, 0, sizeof seen);
            }
        }
        return;
    }
    /* Hardware encodes count-1 in four bits. */
    u32 addr = (u32)p[3] << 8 | p[4];
    for (u32 i = 5; i < n; i += 64, addr += 16) {
        u32 bytes = n - i < 64 ? n - i : 64;
        u8 head[] = {GX_LOAD_XF, 0, (u8)(bytes / 4 - 1), (u8)(addr >> 8), (u8)addr};
        append(head, sizeof head);
        append(p + i, bytes);
    }
}

void gc_snapshot_mem(const u8 *data, u32 size)
{
    if (!current->size) start_interval();
    u32 pos = (u32)(data - gc_mem1);
    if (pos >= GC_MEM1_SIZE || size > GC_MEM1_SIZE - pos) { failed = 1; return; }
    for (u32 a = pos & ~(PAGE-1); !failed && a < pos + size; a += PAGE) {
        if (seen[a/PAGE] && !memcmp(shadow + a, gc_mem1 + a, PAGE)) continue;
        u32 n = current->count;
        if (n == current->capacity) {
            if (n >= LIMIT / sizeof(Change) / 2) { failed = 1; return; }
            current->capacity = current->capacity ? 2 * current->capacity : 64;
            void *more = realloc(current->changes, current->capacity * sizeof(Change));
            if (!more) { failed = 1; return; }
            current->changes = more;
        }
        seen[a/PAGE] = 1;
        memcpy(shadow + a, gc_mem1 + a, PAGE);
        current->changes[n].row = (Update){command, a, 0, PAGE, 4};
        memcpy(current->changes[n].bytes, shadow + a, PAGE);
        current->count++;
    }
}

static int finish(void)
{
    u32 ring = GC_MEM1_SIZE;
    while (ring && memchr(used + (ring-RING)/PAGE, 1, RING/PAGE)) ring -= RING;
    __int64 end = _ftelli64(stream);
    if (!ring || end < 0 || end > LIMIT-48 || _fseeki64(stream, start + sizeof(Header), SEEK_SET)) return 0;
    for (u32 i = 0; i < span; ++i) {
        frames[i].base = ring - RING;
        frames[i].end = ring - 32;
    }
    if (fwrite(frames, sizeof(Frame), span, stream) != span || _fseeki64(stream, end, SEEK_SET)) return 0;
    int ok = qa_snapshot_finish(writer);
    writer = NULL;
    return ok;
}

void gc_snapshot_vblank(void)
{
    if (++vb <= base || !display) return;
    if (!writer && !begin()) failed = 1;
    if (!failed) {
        Frame *f = &frames[index];
        f->fifo.offset = written;
        put(display->fifo, display->size);
        u8 nop = GX_NOP;
        put(&nop, 1);
        f->fifo.count = display->size + 1;
        f->updates.offset = written;
        f->updates.count = display->count;
        u64 data = written + sizeof(Update) * display->count;
        if (data + (u64)PAGE * display->count > LIMIT) failed = 1;
        for (u32 i = 0; i < display->count; ++i) {
            Update row = display->changes[i].row;
            used[row.addr / PAGE] = 1;
            row.offset = data + i * PAGE;
            put(&row, sizeof row);
        }
        for (u32 i = 0; i < display->count; ++i) put(display->changes[i].bytes, PAGE);
        if (!failed && ++index < span) return;
        if (!failed && finish()) gc_snapshot_pending = 0;
    }
    if (!gc_snapshot_close()) port_exit("GameCube snapshot failed", 2);
    else port_log("qa: wrote %u VI frames to %s\n", span, path);
}
