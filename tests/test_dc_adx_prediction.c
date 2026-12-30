/* Exercise the prediction callback with the real checkpoint manager, ADX decoder and mixer.
 * One small memory block stands in for the guest address space. No guest or device runs. */
#include <assert.h>

#include "checkpoint.h"
#include "media/media.h"

static struct { u32 vb, value; int mix_task; } guest;
#undef GUEST_RAM_BASE
#undef GUEST_RAM_SIZE
#undef GUEST_P4_CCN
#define GUEST_RAM_BASE (&guest)
#define GUEST_RAM_SIZE ((u32)sizeof guest)
#define GUEST_P4_CCN 0
/* dc_rewind.c and dc_rewind_memory.c have separate retained byte counts. */
#define retained memory_retained
#include "dc_rewind_memory.c"
#undef retained
#include "prediction.h"

MediaTalk *dc_talk_new(void);
GfxState g_gfx;
PvrState g_pvr;
int g_pvr_framed, g_scrub_replaying;
u32 g_perf_depth;
u8 port_sq_hw[64];
const ConsoleRewindOps *console_rewind_ops;
static u32 seed, advances, restarts;
static u64 ticks;
static int online;
NpSession *np_current(void) { return online ? (NpSession *)&online : NULL; }
void dc_net_advance(void) { ++advances; }
void dc_net_clean_extra(void) { ++restarts; }
void dc_audio_restored(void) {}
/* The device survives a restore. Its task registration rewinds with the guest. */
static int g_started, g_deferred, g_device, registrations;
static HANDLE g_dump = INVALID_HANDLE_VALUE, g_keys = INVALID_HANDLE_VALUE;
static const char *g_dump_path, *g_keys_path;
static void *g_stream;
static void tick(void *p) { (void)p; abort(); }
static void open_device(void) { abort(); }
static void dump_header(void) { abort(); }
u32 host_fast_until(void) { return 0; }
void aica_key_log(AicaKeyLog fn) { (void)fn; abort(); }
#define g_tick_task guest.mix_task
#define port_create_file CreateFileA
#include "audio_start.h"
#undef port_create_file
#undef g_tick_task
u32 pg_video_play(const char *file, float rate) { (void)file; (void)rate; abort(); }
s32 pg_media_clip_gain(const PgMediaClip *clip) { (void)clip; abort(); }
void port_log(const char *fmt, ...) { (void)fmt; }
void gfx_pump(void) {}
void gfx_lock(void) {}
void gfx_unlock(void) {}
int gfx_movie_on(void) { return 0; }
int gfx_present_nowait_wanted(void) { return 0; }
void gfx_present_nowait(int i) { (void)i; }
u32 pg_video_game_open(void) { return 0; }
int pg_video_query(u32 v, PgVideoStatus *s) { (void)v; (void)s; return 0; }
void gfx_movie_show(const u8 *y, const u8 *b, const u8 *r, u32 a, u32 c, u32 w, u32 h)
{ (void)y; (void)b; (void)r; (void)a; (void)c; (void)w; (void)h; }
void gfx_movie_hide(void) {}
void port_add_vblank_task(PortVblankFn f, void *p) { assert(f == tick && !p); ++registrations; }
int dc_maple_writing(void) { return 0; }
int port_in_vblank_task(void) { return 0; }
void port_vram_sync(void) {}
void dc_vram_restore(void) {}
u8 *dc_vram_shadow(void) { return NULL; }
void pvr_tex_invalidate(u32 a, u32 n) { (void)a; (void)n; }
u8 *pvr_vram(void) { return NULL; }
u8 *aica_ram(void) { return NULL; }
volatile u32 *guest_hw_regs(void) { return NULL; }
void *dc_p4_block(u32 i) { (void)i; return NULL; }
void *dc_utlb_array(u32 i) { (void)i; return NULL; }
u8 *dc_rf_stack(u32 i) { (void)i; return NULL; }
u8 *dc_game_region(u32 i, u32 *n) { return dc_game_region_none(i, n); }
u32 port_vblank_count(void) { return guest.vb; }
u32 port_rand_state(void) { return seed; }
volatile u32 *port_rand_word(void) { return &seed; }
int host_fixed_clock(void) { return 1; }
void host_set_fixed_clock(int i) { (void)i; }
u64 *host_virt_ptr(void) { return &ticks; }
void host_virt_to_tick(void) {}
void dc_clock_capture(DcClock *c) { (void)c; }
void dc_clock_restore(const DcClock *c) { (void)c; }
void dc_clock_discard(void) {}
void dc_native_c_reset(void) {}
u32 sh4_stc_vbr(void) { return 0; }
void sh4_ldc_vbr(u32 v) { (void)v; }
void sh4_context_save(Sh4Context *c) { (void)c; }
void sh4_context_load(const Sh4Context *c) { (void)c; }
DcStacks *dc_coro_capture(u32 *bytes) { *bytes = 0; return (DcStacks *)&ticks; }
void dc_coro_release(DcStacks *s) { (void)s; }
void dc_coro_restore(DcStacks *s) { (void)s; }
void session_cursor(SessionCursor *c) { (void)c; }
void session_truncate(const SessionCursor *c) { (void)c; }
void session_netplay_inputs(int i) { (void)i; }
void session_confirmed_pads(u32 t, u32 m, HostPad p[HOST_PADS], s8 r[HOST_PADS][2]) { (void)t; (void)m; (void)p; (void)r; }
void input_ex_note(const HostPad *p) { (void)p; }
int rewind_option(const char *a, const char *v) { (void)a; (void)v; return 0; }
int rewind_evict_oldest(void) { return 0; }
void rewind_reset(void) {}
void rewind_preview_fail(const char *why) { (void)why; abort(); }

static void start(MediaTalk *talk, u8 code)
{
    static const u8 header[32] = {0x80, 0, 0, 28, 3, 18, 4, 1, 0, 0, 0x56, 0x22,
                                 0, 0, 2, 0, 1, 0xf4, 3, 0, 0, 0, 0, 0, 0, 0, '(', 'c', ')', 'C', 'R', 'I'};
    enum { SIZE = 32 + 16 * 18 };
    u8 *p = media_talk_load(talk, SIZE);
    assert(p);
    memcpy(p, header, sizeof header);
    for (int i = 32; i < SIZE; i += 18) {
        p[i] = 0;
        p[i + 1] = 4;
        memset(p + i + 2, code, 16);
    }
    assert(media_talk_start(talk, SIZE));
}

int main(void)
{
    size_t bytes = 0;
    console_rewind_ops = &ops;
    parked = 1;
    guest.vb = 1;
    boot = dc_net_capture(NULL, 1, &bytes);
    history = calloc(7615, sizeof *history);
    assert(boot && history);
    active = online = 1;
    count = 7615;
    guest.vb = 7616;
    guest.value = 42;
    void *before = dc_net_capture(NULL, guest.vb, &bytes);
    assert(before && bytes);
    MediaTalk *talk = dc_talk_new();
    assert(talk);
    start(talk, 0x1f);
    s16 warm[74] = {0}, expected[1024] = {0}, actual[1024] = {0}, silence[1024] = {0};
    media_mix(warm, 37);
    assert(guest.mix_task && registrations == 1);
    guest.vb += 5;
    assert(restore_prediction(NULL, before));
    assert(g_started && !guest.mix_task);
    assert(guest.vb == 7616 && !restarts && !advances);
    media_mix(actual, 512);
    assert(!memcmp(actual, silence, sizeof actual));
    assert(dc_talk_new() == talk);
    dc_net_release(NULL, before);
    start(talk, 0x1f);
    media_mix(warm, 37);
    void *token = dc_net_capture(NULL, guest.vb, &bytes);
    assert(token && bytes && guest.mix_task && registrations == 2);
    media_mix(expected, 512);
    assert(memcmp(expected, silence, sizeof expected));
    u32 pos = media_talk_pos(talk);
    for (int i = 0; i < 2; ++i) {
        start(talk, 0x78);
        if (i) media_talk_stop(talk);
        guest.vb += 5;
        guest.value = 99;
        assert(restore_prediction(NULL, token));
        assert(guest.vb == 7616 && guest.value == 42 && !restarts && !advances);
        memset(actual, 0, sizeof actual);
        media_mix(actual, 512);
        assert(media_talk_pos(talk) == pos && !memcmp(actual, expected, sizeof actual));
    }
    assert(registrations == 2);
    dc_rewind_barrier();
    assert(!dc_net_restore(NULL, token)); /* unsafe transitions still invalidate predictions */
    dc_net_release(NULL, token);
    assert(dc_net_restore(NULL, boot));
    dc_net_release(NULL, boot);
    assert(!dc_memory_bytes() && !retained);
    free(history);
    return 0;
}
