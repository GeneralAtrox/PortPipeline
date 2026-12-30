/* xb_gpu.c, shaders, blending, sampling, the draw, resolve, present and the frame dump (one translation unit with it, for its device; here for the 400-line cap) */
/* A row's host shader objects, from the build's bytecode (gen_xbox.py compiles every converted shader once and links it in, so the game never waits
 * on the compiler: the user's run of 2026-11-12 compiled 203 during play, 8.2 s in all). A row with no bytecode (a build without the compiler) is
 * compiled here from its HLSL as before. *compiled says which */
extern int g_fcap_on;   /* port/base/frame_capture.h: xb_gpu.c takes it in after this file (xb_gpu_fcap.h); the indexed draw tests it here */
static void make_host_objects(HostShader *h, const XbShader *s, int *compiled)
{
    *compiled = 0;
    h->addr = s->addr;
    /* The offline use mask covers groups of four registers. Bind a prefix
     * through the last group, rounded up to D3D11.1's 16-register units.
     * Dynamic indexing or absent metadata keeps the full 256 registers. */
    h->registers = 256;
    if (s->cgrp_ok)
        while (h->registers > 16 && !(s->cgrp >> ((h->registers - 16) / 4))) h->registers -= 16;
    if (!s->is_ps && s->vs_prefix && s->vs_prefix <= 256 && !(s->vs_prefix & 15u))
        h->registers = s->vs_prefix;
    h->vertex_texture = s->vertex_texture;
    if (s->is_ps) {
        const char *decl = s->hlsl;
        while (decl && (decl = strstr(decl, "Texture3D tex")) != NULL) {
            decl += strlen("Texture3D tex");
            unsigned slot = (unsigned)strtoul(decl, NULL, 10);
            if (slot < XB_TEX_SLOTS) h->volume_slots |= 1u << slot;
        }
        /* UE screen-position transforms convert the original clip-space
         * interpolator to UV. The aspect pass scales only SV_Position. */
        const char *tag = "constant ScreenPositionScaleBias: register set 2, c";
        decl = s->hlsl ? strstr(s->hlsl, tag) : NULL;
        if (decl && strstr(s->hlsl, "constant DepthBufferTexture: register set 3,")) {
            unsigned row = (unsigned)strtoul(decl + strlen(tag), NULL, 10);
            if (row < 256) h->screen_bias = row + 1;
        }
        if (s->code_len) ID3D11Device_CreatePixelShader(s_dev, xb_shader_dxbc + s->code_off, s->code_len, 0, &h->ps);
        else {
            ID3DBlob *code = compile(s->hlsl, "ps_5_0", "pixel shader");
            ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &h->ps);
            ID3D10Blob_Release(code);
            *compiled = 1;
        }
        return;
    }
    if (s->code_len) h->vs_bytes = xb_shader_dxbc + s->code_off, h->vs_len = s->code_len;
    else {
        h->vs_code = compile(s->hlsl, "vs_5_0", "vertex shader");
        h->vs_bytes = ID3D10Blob_GetBufferPointer(h->vs_code), h->vs_len = ID3D10Blob_GetBufferSize(h->vs_code);
        *compiled = 1;
    }
    ID3D11Device_CreateVertexShader(s_dev, h->vs_bytes, h->vs_len, 0, &h->vs);
    if (s->gs_rect) {
        if (s->gs_len) ID3D11Device_CreateGeometryShader(s_dev, xb_shader_dxbc + s->gs_off, s->gs_len, 0, &h->gs);
        else {
            ID3DBlob *code = compile(s->gs_rect, "gs_5_0", "rect list geometry shader");
            ID3D11Device_CreateGeometryShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &h->gs);
            ID3D10Blob_Release(code);
            *compiled = 1;
        }
    }
}

static void make_host(HostShader *h, const XbShader *s, int *compiled)
{
    u64 began = hitch_begin();
    make_host_objects(h, s, compiled);
    hitch_end(HT_SHADER, began);
}

/* Before play: worker threads make every row with bytecode (the device is free-threaded), and the first draw waits for them, so no shader is made
 * during play. XB_SHADER_PRECREATE=0 leaves each to its first draw, as before (from bytecode, not compiled). The line "shaders' objects made
 * before play" gives the start-up cost; a shader made at a draw after the first shown frame logs "made in play" */
static volatile LONG s_pre_next, s_pre_left, s_pre_made;
static HANDLE s_pre_event;
static LARGE_INTEGER s_pre_t0;
static unsigned s_in_play;

static DWORD WINAPI precreate_worker(LPVOID unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        LONG i = InterlockedIncrement(&s_pre_next) - 1;
        const XbShader *s;
        int compiled;
        if ((unsigned)i >= xb_shader_count) break;
        s = &xb_shader_table[i];
        if (!s->hlsl || !s->code_len) continue;
        if (InterlockedCompareExchange(&s_shader_state[i], 1, 0) != 0) continue;
        make_host(&s_shader[i], s, &compiled);
        InterlockedExchange(&s_shader_state[i], 2);
        InterlockedIncrement(&s_pre_made);
    }
    if (InterlockedDecrement(&s_pre_left) == 0) {
        LARGE_INTEGER t1, hz;
        QueryPerformanceCounter(&t1), QueryPerformanceFrequency(&hz);
        port_log("d3d host: %ld shaders' objects made before play from build-time bytecode in %.0f ms (%u rows)\n", (long)s_pre_made,
                 (double)(t1.QuadPart - s_pre_t0.QuadPart) * 1000.0 / (double)hz.QuadPart, xb_shader_count);
        SetEvent(s_pre_event);
    }
    return 0;
}

static void gpal_make_cs(void);   /* xb_gpu_pal.h: XB_GPU_PAL's compute shader, before play */
static void shaders_precreate_start(void)
{
    const char *e = getenv("XB_SHADER_PRECREATE");
    unsigned i, n, with_code = 0;
    SYSTEM_INFO si;
    if (s_shader) return;
    gpal_make_cs();
    s_shader = (HostShader *)calloc(xb_shader_count ? xb_shader_count : 1, sizeof *s_shader);
    s_shader_state = (volatile LONG *)calloc(xb_shader_count ? xb_shader_count : 1, sizeof *s_shader_state);
    if (!s_shader || !s_shader_state) xb_stop("d3d_host", "no memory for the shader table's host objects", xb_shader_count);
    for (i = 0; i < xb_shader_count; i++) with_code += xb_shader_table[i].hlsl && xb_shader_table[i].code_len;
    if ((e && e[0] == '0') || !with_code) {
        port_log("d3d host: shaders made at their first draw (%s; %u of %u rows have build-time bytecode)\n", with_code ? "XB_SHADER_PRECREATE=0" : "no bytecode in this build",
                 with_code, xb_shader_count);
        return;
    }
    GetSystemInfo(&si);
    n = si.dwNumberOfProcessors > 2 ? si.dwNumberOfProcessors / 2 : 1;
    if (n > 8) n = 8;
    s_pre_left = (LONG)n;
    s_pre_event = CreateEventA(0, TRUE, FALSE, 0);
    QueryPerformanceCounter(&s_pre_t0);
    port_log("d3d host: making %u shaders' objects from build-time bytecode on %u threads before play\n", with_code, n);
    for (i = 0; i < n; i++) {
        HANDLE t = CreateThread(0, 0, precreate_worker, 0, 0, 0);
        if (t) CloseHandle(t);
        else if (InterlockedDecrement(&s_pre_left) == 0) SetEvent(s_pre_event);
    }
}

static const XbShader *shader_search(u32 addr)   /* the table is by address (tools/shader_convert.py c_table) */
{
    unsigned lo = 0, hi = xb_shader_count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (xb_shader_table[mid].addr == addr) {
            /* XB_SHADER_NO_PRED=1, for side-by-side runs: a shader that uses the predicate (tools/shader_convert.py, 2026-11-07) is
             * treated as it was before then, a row with no text, so its draws are skipped again */
            static int no_pred = -1;
            static XbShader blank[4];
            static unsigned next;
            if (no_pred < 0) no_pred = getenv("XB_SHADER_NO_PRED") != 0;
            if (xb_shader_table[mid].hlsl && ((no_pred && strstr(xb_shader_table[mid].hlsl, "bool p0")) || (!xb_cube_on() && strstr(xb_shader_table[mid].hlsl, "xb_cube")))) {   /* XB_CUBE=0 likewise for cube maps */
                XbShader *b = &blank[next++ & 3];
                *b = xb_shader_table[mid], b->hlsl = 0, b->why = strstr(xb_shader_table[mid].hlsl, "xb_cube") && !xb_cube_on() ? "a cube map (XB_CUBE=0)" : "predicates (XB_SHADER_NO_PRED)";
                return b;
            }
            return &xb_shader_table[mid];
        }
        if (xb_shader_table[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

#include "xb_gpu_find.h"   /* XB_SHADER_FIND_KEPT: xb_shader_find */

/* XB_CONST_FAST (on by default; =0 every draw copies and uploads all 512 registers, as before): registers are copied only when they differ,
 * and a constant buffer is mapped and filled only when one of its registers changed since its last upload (s_const_dirty, cleared before the
 * copy so a register set during it is sent at the next draw). XB_CONST_CHECK=1 keeps the last upload and counts skipped uploads that would
 * have sent other bytes (logged once at the first) */
static volatile LONG s_const_dirty[2] = {1, 1};
static float s_const_sent[2][256 * 4];   /* XB_CONST_CHECK: the last upload */
static LONG64 s_const_skips, s_const_skips_bad;
#include "xb_gpu_ring.h"   /* XB_CONST_DIRTY's count of writes, XB_CB_RING: ring_room, ring_put, bind_cb */

#include "xb_gpu_sfcheck.h"   /* XB_SET_FILTER_CHECK: sf_check */

static int gpu_const_fast(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_CONST_FAST"); on = !(e && e[0] == '0'); }
    return on;
}

static int gpu_const_check(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_CONST_CHECK"); on = e && e[0] == '1'; }
    return on;
}

void xb_gpu_set_constants(int pixel, unsigned first, unsigned count, const float *v)
{
    float *d;
    if (first + count > 256) count = first < 256 ? 256 - first : 0;
    d = &s_const[pixel ? 1 : 0][first * 4];
    if (gpu_const_fast() && !memcmp(d, v, count * 16)) return;
    memcpy(d, v, count * 16);
    s_const_dirty[pixel ? 1 : 0] = 1;
    InterlockedIncrement(&s_const_epoch[pixel ? 1 : 0]);
}

long xb_gpu_const_epoch(int pixel) { return s_const_epoch[pixel ? 1 : 0]; }

const float *xb_gpu_constants(int pixel) { return s_const[pixel ? 1 : 0]; }
