/* NV2A z-pass reports and the D3D8 visibility-test API share the host depth
 * buffer's occlusion counter. Readback is polled without stalling the GPU.
 * Nearest existing: port/base/pace.c supplies the yield for blocking checkpoint reads. */
#define COBJMACROS
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "base.h"
#include "present.h"

#define ZPASS_REPORT 1u
#define QUERY_PENDING 0x88760828u
#define INVALID_CALL 0x8876086Cu
#define OUT_OF_MEMORY 0x8007000Eu
#define REPORT_SLOTS 4096u

typedef struct Visibility {
    ID3D11Query *counter;
    u64 timestamp;
    double density;
    u32 pixels, report;
    int issued, fresh; /* fresh: ended, and the guest has not read it yet */
} Visibility;

typedef struct RawReport {
    Visibility result;
    struct RawReport *next;
} RawReport;

static Visibility s_api[REPORT_SLOTS];
static RawReport *s_first, **s_last = &s_first;
static ID3D11Query *s_active, *s_ended;
static u32 s_partial;
static double s_density;

static void release(ID3D11Query **q)
{
    if (*q) ID3D11Query_Release(*q);
    *q = NULL;
}

static void disable_count(void)
{
    if (!s_active) return;
    release(&s_ended);
    gfx_lock();
    ID3D11DeviceContext_End(g_gfx.ctx, (ID3D11Asynchronous *)s_active);
    gfx_unlock();
    s_ended = s_active;
    s_active = NULL;
}

static void clear_count(void)
{
    disable_count();
    release(&s_ended);
    s_partial = 0;
}

static int enable_count(void)
{
    const D3D11_QUERY_DESC desc = {D3D11_QUERY_OCCLUSION, 0};
#ifndef XBP_GPU_REPLAY
    /* Scripted and live rooms set the deterministic clock before the first
     * guest instruction. Never create a host counter in that mode. Both
     * GET_REPORT and EndVisibilityTest then issue an immediately available
     * zero count with the guest timestamp, independent of scale and MSAA. */
    if (xbp_deterministic_clock) return 1;
#endif
    if (s_active) return 1;
    if (!g_gfx.dev || FAILED(ID3D11Device_CreateQuery(g_gfx.dev, &desc, &s_active))) return 0;
    gfx_lock();
    s_density = 0;
    ID3D11DeviceContext_Begin(g_gfx.ctx, (ID3D11Asynchronous *)s_active);
    gfx_unlock();
    return 1;
}

static void issue(Visibility *v)
{
    disable_count();
    release(&v->counter);
    v->density = s_density;
    v->counter = s_ended;
    s_ended = NULL;
    v->timestamp = xbp_now_ms();
    v->pixels = s_partial;
    s_partial = 0;
    v->issued = 1;
    v->fresh = 1;
}

static int read_counter(Visibility *v, int wait)
{
    UINT64 samples;
    HRESULT hr;
    if (!v->issued) return 0;
    if (!v->counter) return 1;
    gfx_lock();
    hr = ID3D11DeviceContext_GetData(g_gfx.ctx, (ID3D11Asynchronous *)v->counter, &samples, sizeof samples, 0);
    while (hr == S_FALSE && wait) {
#ifndef XBP_GPU_REPLAY
        pace_nap_until(0, 0); /* An expired deadline yields once without sleeping. */
#endif
        hr = ID3D11DeviceContext_GetData(g_gfx.ctx, (ID3D11Asynchronous *)v->counter, &samples, sizeof samples, 0);
    }
    gfx_unlock();
    if (hr != S_OK) return 0;
    /* The draw owns the scale. The guest may have switched render
     * targets or changed viewport before polling either report API. */
    double pixels = (double)samples / (v->density > 0 ? v->density : 1.0);
    v->pixels = pixels >= UINT32_MAX - v->pixels ? UINT32_MAX : v->pixels + (u32)(pixels + 0.5);
    release(&v->counter);
    return 1;
}

/* A visibility test can span many Swaps. End its host segment at the
 * checkpoint and resume counting from the saved subtotal. No draws can
 * intervene while the guest is parked. Only issue() publishes the result. */
static int split_count(void)
{
    if (!s_active) return 1;
    Visibility part = {0};
    disable_count();
    part.issued = 1;
    part.counter = s_ended;
    part.density = s_density;
    part.pixels = s_partial;
    s_ended = NULL;
    int ok = read_counter(&part, 1);
    release(&part.counter);
    s_partial = part.pixels;
    return enable_count() && ok;
}

int xbp_query_counting(void) { return s_active != NULL; }

void xbp_query_draw(double samples_per_pixel)
{
    if (!s_active || xbp_legacy_video()) return;
    /* Only split a live counter when the scale actually changes. */
    if (s_density && s_density != samples_per_pixel && !split_count()) return;
    s_density = samples_per_pixel;
}

static int available(Visibility *v) { return read_counter(v, 0); }

#ifndef XBP_GPU_REPLAY
#include "xbp_rewind_internal.h"
/* Every attempt on a fresh result tapes readiness, then only a ready result tapes pixels.
 * A pending FIFO head ends this flush even on a faster replay GPU. Only the guest API
 * waits in live play. A failed read leaves the counter and fresh bit for the next attempt. */
static int settle(Visibility *v, int wait)
{
    static int told;
    if (!v->issued || !v->fresh) return v->issued;
    /* A broken tape zeroes events. Let the guest reach the rollback tick instead of polling forever. */
    u8 pending = !xbp_state_loading && !read_counter(v, wait);
    xbp_state_event(&pending, sizeof pending);
    if (pending) return 0;
    u32 pixels = v->pixels;
    xbp_state_event(&pixels, sizeof pixels);
    /* Replay's host sample is diagnostic only. If it fails, the owner retains the
     * counter until the report is retired or the API slot is reused. */
    if (xbp_state_loading && read_counter(v, 1) && v->pixels != pixels && !told++)
        port_log("xbox state: tick %u: visibility count %u recorded, %u from this run's GPU (replayed as recorded)\n",
                 xbp_frame_number(), pixels, v->pixels);
    v->pixels = pixels;
    v->fresh = 0;
    return 1;
}
#else
static int settle(Visibility *v, int wait) { (void)wait; return available(v); }
#endif

static void write_report(const Visibility *v)
{
    wr32(v->report, (u32)v->timestamp);
    wr32(v->report + 4u, (u32)(v->timestamp >> 32));
    wr32(v->report + 8u, v->pixels);
    wr32(v->report + 12u, 0);
}

void xbp_query_poll(void)
{
    while (s_first && settle(&s_first->result, 0)) {
        RawReport *done = s_first;
        write_report(&done->result);
        release(&done->result.counter);
        s_first = done->next;
        free(done);
    }
    if (!s_first) s_last = &s_first;
}

int xbp_query_method(u32 method, u32 value)
{
    switch (method) {
    case 0x17C8u: /* CLEAR_REPORT_VALUE */
        if (value != ZPASS_REPORT) return 0;
        clear_count();
        return 1;
    case 0x17CCu: /* SET_ZPASS_PIXEL_COUNT_ENABLE */
        if (value) return enable_count();
        disable_count();
        return 1;
    case 0x17D0u: { /* GET_REPORT */
        u32 report = XBP_KSEG | (value & 0x00FFFFFFu);
        RawReport *pending;
        if (value >> 24 != ZPASS_REPORT) return 0;
        if (!xbp_ram(report, 16u)) return 0;
        pending = (RawReport *)calloc(1, sizeof *pending);
        if (!pending) return 0;
        pending->result.report = report;
        issue(&pending->result);
        *s_last = pending;
        s_last = &pending->next;
        return 1;
    }
    default:
        return 0;
    }
}

int xbp_query_call(const char *name, XbCpu *c, u32 *ret)
{
    u32 index;
    if (!strcmp(name, "D3DDevice_BeginVisibilityTest")) {
        clear_count();
        *ret = enable_count() ? 0 : OUT_OF_MEMORY;
    } else if (!strcmp(name, "D3DDevice_EndVisibilityTest")) {
        index = D3A(0);
        if (index >= REPORT_SLOTS) return *ret = INVALID_CALL, 1;
        issue(&s_api[index]);
        *ret = 0;
    } else if (!strcmp(name, "D3DDevice_GetVisibilityTestResult")) {
        index = D3A(0);
        if (index >= REPORT_SLOTS) return *ret = INVALID_CALL, 1;
        if (!settle(&s_api[index], 1)) return *ret = QUERY_PENDING, 1;
        if (D3A(1)) wr32(D3A(1), s_api[index].pixels);
        if (D3A(2)) {
            wr32(D3A(2), (u32)s_api[index].timestamp);
            wr32(D3A(2) + 4u, (u32)(s_api[index].timestamp >> 32));
        }
        *ret = 0;
    } else return -1;
    return 1;
}

#ifndef XBP_GPU_REPLAY
typedef struct RwQueries {
    Visibility api[REPORT_SLOTS];
    RawReport *first;
    ID3D11Query *ended;
} RwQueries;
static RwQueries queries[RW_TOTAL];

void xbp_net_queries(RwState *s)
{
    if (s_active || s_ended || s_first) { s->failed = 1; return; }
    for (u32 i = 0; i < REPORT_SLOTS; ++i) {
        Visibility *v = &s_api[i];
        if (v->counter && !available(v)) { s->failed = 1; return; }
        RW(v->timestamp); RW(v->pixels); RW(v->report); RW(v->issued);
    }
}

static void drop_queries(Visibility *api, RawReport **head)
{
    for (u32 i = 0; i < REPORT_SLOTS; ++i) release(&api[i].counter);
    while (*head) {
        RawReport *r = *head;
        release(&r->result.counter);
        *head = r->next;
        free(r);
    }
}

void rw_query_drop(unsigned slot)
{
    RwQueries *q = &queries[slot];
    drop_queries(q->api, &q->first);
    release(&q->ended);
}

/* Ended queries are immutable. Keep a reference even across guest reads. */
void rw_query(RwState *s)
{
    RwQueries *q = &queries[s->slot];
    Visibility *api = s->load ? s_api : q->api;
    RawReport **out = s->load ? &s_first : &q->first;
    RawReport *in = s->load ? q->first : s_first;
    ID3D11Query **end = s->load ? &s_ended : &q->ended;
    int active = s_active != NULL;
    if (!s->load && !split_count()) { s->failed = 1; return; }
    RW(active);
    if (s->load) {
        clear_count();
        drop_queries(s_api, &s_first);
        if (active && !enable_count()) { s->failed = 1; return; }
    }
    RW(s_partial); RW(s_density);
    *end = s->load ? q->ended : s_ended;
    if (*end) ID3D11Query_AddRef(*end);
    memcpy(api, s->load ? q->api : s_api, sizeof s_api);
    for (u32 i = 0; i < REPORT_SLOTS; ++i)
        if (api[i].counter) ID3D11Query_AddRef(api[i].counter);
    for (; in; in = in->next) {
        if (!s->load) s->extra += sizeof *in;
        *out = (RawReport *)malloc(sizeof *in);
        if (!*out) { s->failed = 1; return; }
        **out = *in;
        if (in->result.counter) ID3D11Query_AddRef(in->result.counter);
        out = &(*out)->next;
        *out = NULL;
    }
    if (s->load) s_last = out;
}
#endif
