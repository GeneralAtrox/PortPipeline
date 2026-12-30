/* The write-gather pipe (0xcc008000). While linked to CP, commands are decoded as soon as they are complete and CP's
 * read pointer follows PI's write pointer. With CP unlinked, GX can redirect PI to a display-list buffer. Gather
 * bursts write guest memory there, and the commands are decoded only when the GPU later reads the list via CALL_DL.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_d3d.c replaces a library at its call sites; on the GameCube the
 * GX library is translated and its output, the command stream, is what the kit reads. */
#include "gc_rewind_internal.h"
#include <windows.h>
#include <stdio.h>
#include <intrin.h>
#pragma intrinsic(_byteswap_ushort, _byteswap_ulong)
#include <string.h>
#include "gc_gx_fcap.h"
#include "base.h"
#ifndef GC_GPU_REPLAY
#include "gc_gx_dlcache.h"
#endif

#include "gc_wgp.h"
#define GATHER_BYTES 32u
#define PI_FIFO_ADDR 0x03FFFFE0u
#define PI_FIFO_WRAP 0x04000000u
GcWgp gc_wgp;
static u8 s_gather[GATHER_BYTES];
static u32 s_gather_len;
static u64 s_bytes;
static u32 s_cmds[256], s_bad, s_dl_calls, s_lost;
#ifdef GC_GPU_REPLAY
static u32 s_max_draw, s_draw;
static int s_cut, s_invalid;
#endif

static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

/* The length of the command at p, as far as avail bytes tell (more than avail while its header is not all there); ~0u if
 * the byte is no command */
static u32 length(const u8 *p, u32 avail)
{
    u32 op = p[0];
    switch (op) {
    case GX_NOP: case GX_INVL_VC: case GX_METRICS: return 1;
    case GX_LOAD_CP: return 6;
    case GX_LOAD_BP: case GX_LOAD_INDX_A: case GX_LOAD_INDX_B: case GX_LOAD_INDX_C: case GX_LOAD_INDX_D: return 5;
    case GX_CALL_DL: return 9;
    case GX_LOAD_XF: return avail >= 3 ? 5u + 4u * (be16(p + 1) + 1u) : 3u;
    default:
        if (op < 0x80u) return ~0u;
        return avail >= 3 ? 3u + be16(p + 1) * gx_vertex_size(op & 7u) : 3u;
    }
}

#ifndef GC_GPU_REPLAY
static u32 s_started = UINT32_MAX; /* the frame whose first command was seen */
#endif
static u32 count_as(u32 op) { return op >= 0x80u ? op & 0xF8u : op >= GX_LOAD_INDX_A && op <= GX_LOAD_INDX_D ? GX_LOAD_INDX_A : op; }
static void execute(const u8 *p, u32 need, int depth);

/* One command at p (avail bytes): its length, 0 if not all there yet, or ~0u if the byte is no command */
static u32 command(const u8 *p, u32 avail, int depth, u32 *wait_for)
{
    u32 op = p[0], need = length(p, avail);
    if (need == ~0u) return need;
    if (avail < need) {
        if (wait_for) *wait_for = need;
        return 0;
    }
#ifndef GC_GPU_REPLAY
    if (!depth) {
        u32 frame = gc_gx_frames();
        if (s_started != frame) {
            s_started = frame;
            fcap_poll_frame(frame + 1u);
            if (g_fcap_on) gx_fcap_begin();
            gx_pack_start();
        }
    }
    if (gc_snapshot_on && op != GX_CALL_DL) gc_snapshot_cmd(p, need);
#endif
    if (gx_pack_on && !depth) gx_pack_cmd(p, need);
    s_cmds[count_as(op)]++;
    execute(p, need, depth);
    if (gx_pack_on && !depth) gx_pack_check_end();
    return need;
}

/* A display list's commands. In play the list is split once and its commands' places are kept while its bytes hold
 * (gc_gx_dlcache.c); a recording takes each command as it is read, so then it is always split here. */
static void run_list(const u8 *dl, u32 size, int depth)
{
    u32 at = 0;
#ifndef GC_GPU_REPLAY
    int keep = !depth && !gx_recording();
    const GxDlist *list = keep ? gx_dl_find((u32)(dl - gc_mem1), size) : NULL;
    if (list) {
        const GxDlCommand *k = list->command, *end = k + list->count;
        while (k < end && (!k->vertex || k->vertex == gx_vertex_size(dl[k->at] & 7u))) {
            s_cmds[count_as(dl[k->at])]++;
            execute(dl + k->at, k->size, depth + 1);
            k++;
        }
        if (k == end) {
            s_cmds[GX_NOP] += list->nops;
            return;
        }
        at = k->at; /* drawn with another vertex layout this time: the rest is split again */
        keep = 0;
    }
#endif
    for (u32 k; at < size; at += k) {
#ifndef GC_GPU_REPLAY
        if (keep && (k = length(dl + at, size - at)) <= size - at) gx_dl_add(dl + at, at, k);
#endif
        k = command(dl + at, size - at, depth + 1, NULL);
#ifdef GC_GPU_REPLAY
        if (s_cut || s_invalid) break;
        if (!k || k == ~0u) { s_invalid = 1; break; }
#else
        if (!k || k == ~0u) break;
#endif /* a list ends in padding (NOPs) or garbage past its last command */
    }
#ifndef GC_GPU_REPLAY
    if (keep) gx_dl_end();
#endif
}

static void execute(const u8 *p, u32 need, int depth)
{
    u32 op = p[0];
    switch (op) {
    case GX_LOAD_CP: gx_cp_write(p[1], be32(p + 2)); break;
    case GX_LOAD_BP: gx_bp_write(be32(p + 1)); break;
    case GX_LOAD_XF: gx_xf_load(be16(p + 3), p + 5, be16(p + 1) + 1u); break;
    case GX_LOAD_INDX_A: case GX_LOAD_INDX_B: case GX_LOAD_INDX_C: case GX_LOAD_INDX_D: gx_load_indx((op - GX_LOAD_INDX_A) >> 3, be32(p + 1)); break;
    case GX_CALL_DL: {
        u32 addr = be32(p + 1), size = be32(p + 5);
        const u8 *dl = gx_mem(addr, size);
        s_dl_calls++;
        if (gx_trace_on()) port_log("trace call_dl %08x size %u depth %d at %p\n", addr, size, depth, (const void *)dl);
        if (dl && depth < 2) run_list(dl, size, depth);
#ifdef GC_GPU_REPLAY
        else s_invalid = 1;
#endif
        break;
    }
    default:
        if (op >= 0x80u) {
#ifdef GC_GPU_REPLAY
            if (g_fcap_on && s_draw == s_max_draw) { s_cut = 1; break; }
#endif
            gx_draw(op & 0xF8u, op & 7u, be16(p + 1), p + 3, need - 3u);
#ifdef GC_GPU_REPLAY
            if (g_fcap_on && ++s_draw == s_max_draw) s_cut = 1;
#endif
        }
        break;
    }
}

/* The guest observes these pointers only through the CP and PI registers.
 * Accumulate linked writes between accesses, including across partial commands.
 * Resolve before changing the ring, link or write pointer, and bound the sum. */
static u32 s_pending, s_counted;

/* Payload stores only move len. Publish their byte count before the next
 * command, register observation, or checkpoint. */
static void account_payload(void)
{
    u32 n = gc_wgp.len - s_counted;
    s_bytes += n;
    s_pending += n;
    s_counted = gc_wgp.len;
}

void gc_wgp_sync(void)
{
    account_payload();
    u32 n = s_pending;
    if (!n) return;
    s_pending = 0;
    u32 base = gc_reg(0x300Cu, 4), end = gc_reg(0x3010u, 4), wp = gc_reg(0x3014u, 4) & 0x03FFFFFFu;
    if (end > base) {
        wp += n;
        if (wp >= end) wp = base + (wp - base) % (end - base);
        gc_reg_set(0x3014u, wp, 4);
        gc_reg_set(0x0034u, wp & 0xFFFFu, 2), gc_reg_set(0x0036u, wp >> 16, 2); /* CP write pointer */
        gc_reg_set(0x0038u, wp & 0xFFFFu, 2), gc_reg_set(0x003Au, wp >> 16, 2); /* CP read pointer: drained */
        gc_reg_set(0x0030u, 0, 2), gc_reg_set(0x0032u, 0, 2);                   /* read-write distance */
    }
}

void gc_wgp_link(int linked)
{
    account_payload();
    gc_wgp.linked = linked;
    gc_wgp.wait_for = 0;
}

void gc_wgp_reset_gather(void)
{
    s_gather_len = 0;
}

static void record_burst(void)
{
    u32 pi = gc_reg(0x3014u, 4), wp = pi & PI_FIFO_ADDR;
    u32 base = gc_reg(0x300Cu, 4) & PI_FIFO_ADDR, end = gc_reg(0x3010u, 4) & PI_FIFO_ADDR;
    if (base <= wp && wp <= end) {
        u8 *dst = gc_ram(wp, GATHER_BYTES);
        if (dst) memcpy(dst, s_gather, GATHER_BYTES);
        else s_lost += GATHER_BYTES;
        gc_reg_set(0x3014u, wp == end ? base | PI_FIFO_WRAP : (wp + GATHER_BYTES) | (pi & PI_FIFO_WRAP), 4);
    } else {
        s_lost += GATHER_BYTES;
    }
    s_gather_len = 0;
}

/* Most stores are payload bytes. Only enter the decoder on a command boundary. */
static __declspec(noinline) void drain(void)
{
    u32 at = 0, k;
    gc_wgp.wait_for = 0;
    u32 *wait_for = gx_submit_batch_enabled ? &gc_wgp.wait_for : NULL;
    while (at < gc_wgp.len) {
        k = command(gc_wgp.data + at, gc_wgp.len - at, 0, wait_for);
        if (!k) break;
        if (k == ~0u) { /* not a command: skip the byte, as the decoder must keep going */
            s_bad++;
            k = 1;
        }
        at += k;
    }
    if (at && (gc_wgp.len -= at) != 0) memmove(gc_wgp.data, gc_wgp.data + at, gc_wgp.len);
    s_counted = gc_wgp.len;
}

/* Same line boundaries and checkpoint bytes as individual unlinked stores,
 * including the unused suffix of the last line. Source is staged by caller. */
void gc_wgp_gather_bytes(const u8 *bytes, u32 size)
{
    u32 room = GATHER_BYTES - s_gather_len;
    s_bytes += size;
    while (size >= room) {
        memcpy(s_gather + s_gather_len, bytes, room);
        record_burst();
        bytes += room;
        size -= room;
        room = GATHER_BYTES;
    }
    memcpy(s_gather + s_gather_len, bytes, size);
    s_gather_len += size;
}

static __declspec(noinline) void gather(u32 v, int size)
{
    s_bytes += (u32)size;
    u32 at = s_gather_len;
    if (at + (u32)size <= GATHER_BYTES) {
        if (size == 4) {
            u32 word = _byteswap_ulong(v);
            memcpy(s_gather + at, &word, 4);
        } else if (size == 2) {
            u16 half = _byteswap_ushort((u16)v);
            memcpy(s_gather + at, &half, 2);
        } else if (size == 1) s_gather[at] = (u8)v;
        else goto split;
        s_gather_len = at + (u32)size;
        if (s_gather_len == GATHER_BYTES) record_burst();
        return;
    }
split:
    for (int i = size - 1; i >= 0; i--) {
        s_gather[s_gather_len++] = (u8)(v >> (8 * i));
        if (s_gather_len == GATHER_BYTES) record_burst();
    }
}

static __declspec(noinline) void decode(u32 v, u32 size)
{
    if (gc_wgp.len + 4u > GC_PIPE_CAP) { /* a command longer than the pipe's buffer: drop what is held (counted) */
        account_payload();
        s_counted = 0;
        s_lost += gc_wgp.len;
        gc_wgp.len = gc_wgp.wait_for = 0;
    }
    gc_wgp_append(v, size);
    account_payload();
    if (s_pending >= PI_FIFO_WRAP) gc_wgp_sync();
    drain();
}

/* The stores GX's own library makes: an opcode by itself, a header in one store, a register command's last word. They
 * need no search for where a command ends. 0 for any other store, one in a recording or a frame's first command. */
static __forceinline int step(u32 v, u32 size)
{
    u32 at = gc_wgp.len, op = gc_wgp.data[0];
    if (!at) return size == 1u && gc_wgp_first(v & 0xFFu) && gc_wgp_open(v & 0xFFu);
    if (at == 1u && gc_wgp.wait_for == 3u) {
        u32 bytes = op == GX_LOAD_XF ? size == 4u ? 4u * ((v >> 16) + 1u) + 2u : 0u : size == 2u ? (v & 0xFFFFu) * gx_vertex_size(op & 7u) : 0u;
        if (!bytes) return 0;
        gc_wgp_append(v, size);
        gc_wgp.wait_for = 3u + bytes;
        return 1;
    }
#ifndef GC_GPU_REPLAY
    if (size == 4u && at + 4u == gc_wgp.wait_for && op < 0x80u && s_started == gc_gx_frames() && !gx_recording()) {
        gc_wgp_append(v, 4);
        account_payload();
        if (s_pending >= PI_FIFO_WRAP) gc_wgp_sync();
        gc_wgp.wait_for = 0;
        s_cmds[count_as(op)]++;
        if (op == GX_LOAD_BP) gx_bp_write(v);
        else if (op == GX_LOAD_CP) gx_cp_write(gc_wgp.data[1], v);
        else execute(gc_wgp.data, at + 4u, 0);
        gc_wgp.len = s_counted = 0;
        return 1;
    }
#endif
    return 0;
}

void gc_wgp_write(u32 v, int size)
{
    if (gc_wgp.linked && gx_submit_batch_enabled && step(v, (u32)size)) return;
    if (gc_wgp_payload(v, (u32)size)) return;
    if (gc_wgp.linked) decode(v, (u32)size);
    else gather(v, size);
}

#ifdef GC_GPU_REPLAY
int gx_fifo_replay(const u8 *data, u32 size, u32 max_draw, int (*before)(u32, void *), void *ctx)
{
    u32 at = 0;
    s_max_draw = max_draw;
    s_draw = 0;
    s_cut = s_invalid = 0;
    while (at < size) {
        u32 n;
        if (!before(at, ctx)) return -1;
        n = command(data + at, size - at, 0, NULL);
        if (s_invalid || !n || n == ~0u) return -1;
        if (s_cut) return 1;
        at += n;
    }
    return before(at, ctx) ? 0 : -1;
}
#endif

void gc_gx_report(void)
{
    static const struct { u32 op; const char *name; } k[] = {{GX_NOP, "nop"}, {GX_LOAD_CP, "cp"}, {GX_LOAD_XF, "xf"}, {GX_LOAD_BP, "bp"},
        {GX_LOAD_INDX_A, "indx"}, {GX_CALL_DL, "call_dl"}, {GX_INVL_VC, "invl_vc"}, {GX_DRAW_QUADS, "quads"},
        {GX_DRAW_TRIANGLES, "triangles"}, {GX_DRAW_TRISTRIP, "tristrip"}, {GX_DRAW_TRIFAN, "trifan"}, {GX_DRAW_LINES, "lines"},
        {GX_DRAW_LINESTRIP, "linestrip"}, {GX_DRAW_POINTS, "points"}};
    account_payload();
    char line[600];
    int n = sprintf_s(line, sizeof line, "gx pipe: %llu bytes, %u display lists, %u bytes not a command, %u dropped; commands:",
                      (unsigned long long)s_bytes, s_dl_calls, s_bad, s_lost);
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++)
        if (s_cmds[k[i].op]) n += sprintf_s(line + n, sizeof line - n, " %s %u", k[i].name, s_cmds[k[i].op]);
    port_log("%s\n", line);
#ifndef GC_GPU_REPLAY
    gx_dl_report();
#endif
    gx_state_report();
    gx_d3d_report();
}

void gc_state_gx_fifo(GcState *s)
{
    if (!s->load) account_payload();
    GC_FIELD(gc_wgp.len); GC_FIELD(gc_wgp.wait_for); GC_FIELD(s_gather); GC_FIELD(s_gather_len); GC_FIELD(gc_wgp.linked);
    GC_FIELD(s_pending);
    gc_state_bytes(s, gc_wgp.data, gc_wgp.len);
    s_counted = gc_wgp.len;
}
