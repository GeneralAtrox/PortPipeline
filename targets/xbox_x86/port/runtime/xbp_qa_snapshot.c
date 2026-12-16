/* --qa-emit-snapshot VB:PATH (or --qa-dump-snapshot), --qa-snapshot-frames K (1..60, default 1), --qa-snapshot-tier
 * gpupack: the K frames presented from the first shown Swap once VB vertical blanks have passed (VB 0: from the device's
 * first call), the window --qa-start-vblank VB exports, as a QASNAP01 GPU pack
 * (port/base/qa_snapshot_xbox.h) that XemuHelpers replays through pgraph_method() with no guest code. The title's D3D8
 * calls are lowered to NV097 methods (xbp_nv2a_*.c). The UMA bytes the draws read are kept by 4 KB page: a page's first
 * read joins RAM0 whole; a later read that finds other bytes becomes a RAM_PATCH record before that draw.
 * Nearest existing: xbp_d3d_pack.c keeps the same frame as D3D8 calls and byte runs (XBGPU1) for xbp_gpu_replay. */
#include <windows.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_nv097.h"
#include "qa_snapshot.h"
#include "base.h"
#include "console.h"

enum { MAX_K = 60, PAGES = XBP_RAM_SIZE >> 12, TARGETS = 16 };
typedef struct Page {
    u8 cur[4096], init[4096]; /* what the replay's UMA holds now, and held at the frame's start */
    int upload;
} Page;

static int s_requested, s_active, s_failed;
static const char *s_path;
static u32 s_base, s_span = 1u, s_index, s_methods, s_ntargets;
static u64 s_rtc;
static Page *s_pg[PAGES];
static u32 *s_rec, s_shadow[0x800], s_targets[TARGETS][2];
static u8 s_known[0x800];
static size_t s_n, s_cap; /* words */

static void words(const void *p, size_t bytes)
{
    size_t n = (bytes + 3u) / 4u, cap = s_cap ? s_cap : (size_t)1 << 16;
    if (s_failed || !n) return;
    if (s_n + n > s_cap) {
        u32 *r;
        while (cap < s_n + n) cap *= 2u;
        if (!(r = (u32 *)realloc(s_rec, cap * 4u))) {
            s_failed = 1;
            return;
        }
        s_rec = r, s_cap = cap;
    }
    s_rec[s_n + n - 1u] = 0;
    memcpy(s_rec + s_n, p, bytes);
    s_n += n;
}

static void record(u32 op, u32 a, u32 b)
{
    u32 r[3] = {op, a, b};
    words(r, sizeof r);
}

void xbq_method(u32 method, u32 value)
{
    if (!s_active || method >= 0x2000u || (method & 3u)) return;
    record(QA_XB_OP_NV097, method, value);
    s_methods++;
    s_shadow[method >> 2] = value, s_known[method >> 2] = 1;
}

void xbq_state(u32 method, u32 value)
{
    if (method < 0x2000u && s_known[method >> 2] && s_shadow[method >> 2] == value) return;
    xbq_method(method, value);
}

void xbq_statef(u32 method, f32x value)
{
    u32 bits;
    memcpy(&bits, &value, 4);
    xbq_state(method, bits);
}

void xbq_states(u32 method, const u32 *values, u32 n)
{
    for (u32 i = 0; i < n; i++) xbq_state(method + 4u * i, values[i]);
}

static int is_target(u32 phys, u32 n)
{
    for (u32 i = 0; i < s_ntargets; i++)
        if (phys < s_targets[i][0] + s_targets[i][1] && s_targets[i][0] < phys + n) return 1;
    return 0;
}

void xbq_target(u32 phys, u32 n)
{
    if (!s_active || !n || is_target(phys, n) || s_ntargets == TARGETS) return;
    s_targets[s_ntargets][0] = phys, s_targets[s_ntargets][1] = n, s_ntargets++;
}

static void patch(u32 phys, const u8 *bytes, u32 n)
{
    record(QA_XB_OP_RAM_PATCH, phys, n);
    words(bytes, n);
}

static void capture(u32 phys, u32 n, const u8 *upload)
{
    if (!s_active || s_failed || !n || phys >= XBP_RAM_SIZE) return;
    if (n > XBP_RAM_SIZE - phys) n = XBP_RAM_SIZE - phys;
    if (is_target(phys, n)) return;
    for (u32 p = phys >> 12, end = (phys + n - 1u) >> 12; p <= end; p++) {
        const u8 *live = upload ? upload + ((p << 12) - phys) : xbp_ram(XBP_KSEG | (p << 12), 4096u);
        u32 lo = p == phys >> 12 ? phys & 4095u : 0, hi = p == end ? ((phys + n - 1u) & 4095u) + 1u : 4096u;
        Page *g = s_pg[p];
        if (!live) continue;
        if (!g) {
            if (!(g = s_pg[p] = (Page *)malloc(sizeof *g))) {
                s_failed = 1;
                return;
            }
            g->upload = upload != NULL;
            if (upload) memset(g->init, 0, sizeof g->init);
            memcpy(g->init, live, upload ? hi : 4096u);
            memcpy(g->cur, g->init, sizeof g->cur);
            continue;
        }
        if (!upload) g->upload = 0;
        for (u32 i = lo; i < hi;) {
            u32 last = i;
            if (g->cur[i] == live[i]) {
                i++;
                continue;
            }
            for (u32 j = i; j < hi && j - last <= 16u; j++)
                if (g->cur[j] != live[j]) last = j;
            patch((p << 12) + i, live + i, last + 1u - i);
            memcpy(g->cur + i, live + i, last + 1u - i);
            i = last + 1u;
        }
    }
}

void xbq_ram(u32 phys, u32 n) { capture(phys, n, NULL); }

/* Draw*UP takes a CPU pointer. Virtual pages need not be adjacent in UMA,
 * and masking the pointer reads unrelated physical pages. Stage the exact
 * bytes in unused replay pages, reusable until a real resource reads them. */
u32 xbq_upload(u32 addr, u32 n)
{
    u32 phys = addr & XBP_RAM_MASK, run = 0;
    const u8 *src;
    if (addr - XBP_RAM_SIZE >= XBP_RAM_SIZE && !is_target(phys, n)) {
        xbq_ram(phys, n);
        return phys;
    }
    if ((src = xbp_ram(addr, n)) != NULL) {
        for (u32 p = 0; p < PAGES; p++) {
            if ((s_pg[p] && !s_pg[p]->upload) || is_target(p << 12, 4096u)) run = 0;
            else if ((++run << 12) >= n) {
                phys = (p + 1u - run) << 12;
                capture(phys, n, src);
                return phys;
            }
        }
    }
    s_failed = 1;
    return 0;
}

static int number(const char *v, u32 *out, char **end)
{
    if (!v || !strspn(v, "0123456789")) return 0;
    errno = 0;
    *out = strtoul(v, end, 10);
    return !errno;
}

static int bad(const char *why)
{
    fprintf(stderr, "qa-snapshot: %s\n", why);
    exit(2);
}

int xbp_qasnap_option(const char *key, const char *v)
{
    char *end = NULL;
    u32 n;
    if (!strcmp(key, "--qa-snapshot-tier")) {
        if (strcmp(v, "gpupack")) return bad("the Xbox has only the gpupack tier");
    } else if (!strcmp(key, "--qa-snapshot-frames")) {
        if (!number(v, &n, &end) || *end || !n || n > MAX_K) return bad("--qa-snapshot-frames takes 1..60");
        s_span = n;
    } else if (!strcmp(key, "--qa-emit-snapshot") || !strcmp(key, "--qa-dump-snapshot")) {
        if (!number(v, &n, &end) || *end != ':' || !end[1] || s_path)
            return bad("--qa-emit-snapshot takes VB:PATH once");
        s_base = n, s_path = end + 1;
    } else return 0;
    s_requested = 1;
    return 2;
}

static void begin(void)
{
    s_active = 1, s_failed = 0, s_index = s_methods = s_ntargets = 0, s_n = 0;
    s_rtc = 946684800ull + *host_virt_ptr() / VIRT_HZ;
    memset(s_known, 0, sizeof s_known);
    xbq_vertex_reset();
    xbq_begin();
    port_log("qa-snapshot: capturing %u frame(s) from vertical blank %u\n", s_span, port_vblank_count());
}

static int meta(QaSnapshot *w)
{
    char text[768];
    int n = snprintf(text, sizeof text, "{\"schema\":\"phangrade.qa_snapshot.v1\",\"console\":\"xbox\",\"tier\":2,"
        "\"base_vblank\":%u,\"frame_span\":%u,\"game_id\":\"%s\",\"rtc_seed\":%llu,\"ram_byte_order\":\"little\","
        "\"base_unit\":\"vblank\",\"safe_point\":\"d3d_swap\",\"surfaces\":{\"color\":%u,\"zeta\":%u},"
        "\"not_lowered\":{\"immediate\":%u,\"push_buffer\":%u,\"copy_rects\":%u,\"vertex_program\":%u,\"layout\":%u}}",
        s_base, s_span, g_xbp_pack_game, s_rtc, g_xbq_gpu.color_phys, g_xbq_gpu.zeta_phys, g_xbq_skip.immediate,
        g_xbq_skip.push, g_xbq_skip.copy, g_xbq_skip.program, g_xbq_skip.layout);
    return n > 0 && n < (int)sizeof text && qa_snapshot_add(w, "META", 0, text, (u32)n);
}

/* RAM0: runs of captured pages, each run one block */
static int ram0(QaSnapshot *w)
{
    FILE *f = qa_snapshot_begin(w, "RAM0", 0);
    u32 blocks = 0;
    if (!f) return 0;
    for (u32 p = 0; p < PAGES; p++) blocks += s_pg[p] && (!p || !s_pg[p - 1u]);
    if (fwrite(&blocks, 4, 1, f) != 1) return 0;
    for (u32 p = 0; p < PAGES;) {
        u32 q = p, head[2];
        if (!s_pg[p]) {
            p++;
            continue;
        }
        while (q < PAGES && s_pg[q]) q++;
        head[0] = p << 12, head[1] = (q - p) << 12;
        if (fwrite(head, sizeof head, 1, f) != 1) return 0;
        for (; p < q; p++)
            if (fwrite(s_pg[p]->init, 4096u, 1, f) != 1) return 0;
    }
    return !ferror(f);
}

static void finish(void)
{
    QaSnapHeader h = {0};
    QaSnapshot *w = NULL;
    int ok;
    s_active = s_requested = 0;
    h.console_id = QA_CON_XBOX, h.tier = QA_SNAP_TIER_GPUPACK, h.base_vblank = s_base, h.frame_span = s_span;
    h.rtc_unix_sec = s_rtc, h.chunk_count = 4u, h.flags = 0;
    g_xbq_gpu.method_count = s_methods, g_xbq_gpu.frame_count = s_span;
    ok = !s_failed && s_n <= UINT32_MAX / 4u && (w = qa_snapshot_open(s_path, h)) != NULL && meta(w) &&
         qa_snapshot_add(w, "GPU0", 0, &g_xbq_gpu, sizeof g_xbq_gpu) && ram0(w) &&
         qa_snapshot_add(w, "FIFO", 0, s_rec, (u32)(s_n * 4u));
    if (ok) ok = qa_snapshot_finish(w);
    else qa_snapshot_abort(w);
    port_log("qa-snapshot: %s %s: %u frames, %u methods, %zu FIFO bytes\n", ok ? "wrote" : "FAILED to write", s_path,
             s_span, s_methods, s_n * 4u);
    for (u32 p = 0; p < PAGES; p++) free(s_pg[p]), s_pg[p] = NULL;
    free(s_rec), s_rec = NULL, s_n = s_cap = 0;
}

/* The inline ring drains before the public call hook. Count the actual
 * clear or nonempty batch, not state packets, BEGINs or empty flushes. */
void xbp_qasnap_push(void)
{
    if (s_active) g_xbq_skip.push++;
}

/* Before each D3D8 call is answered (xbp_d3d.c). A Swap that shows a frame ends it, as h_swap decides. */
void xbp_qasnap_call(const char *name, XbCpu *c)
{
    int shown = 0;
    if (!s_requested) return;
    if (!strcmp(name, "D3DDevice_Swap")) {
        u32 flags = D3A(0) ? D3A(0) : 5u;
        shown = (flags & (xbp_d3d_copy_swap ? 3u : 4u)) != 0;
    }
    if (!s_active) {
        if (s_base ? !(shown && port_vblank_count() >= s_base) : !g_xd.device) return;
        begin();
        if (s_base) return;
    }
    if (!shown) {
        xbq_call(name, c);
        return;
    }
    record(QA_XB_OP_FRAME_END, s_index, g_xbq_gpu.color_phys);
    if (++s_index == s_span) finish();
}
