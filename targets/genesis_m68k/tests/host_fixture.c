/* The scheduler with the shared host's edges stubbed: no window, device, sound chip or cartridge of a game. It logs the
 * whole machine at every field and saves and loads a state in memory.
 * Compile with GEN_HOST, PLAY and GEN_AUDIO as build_host.py does. test_native_c.py links and runs it.
 *
 * Nearest existing: timing_test.c - it calls the device functions one by one and never runs the loop. */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gen_host.h"
#include "gen_hook.h"
#include "audio/audio.h"
#include "save_state.h"
#include "port_addon.h"

extern u8 cram[128], vsram[128];
int gen_native_owns(u32 pc); /* native_c.h */
#ifdef GEN_NATIVE_C
extern int fixture_inits, fixture_resets, fixture_pc_at_init; /* native_routines.c counts in them */
#else
static int fixture_inits, fixture_resets, fixture_pc_at_init;
#endif
static unsigned limit, save_at, load_at, loaded;
static FILE *out;
static const SaveStateProvider *provider;

static u32 hash(const void *p, size_t n, u32 h)
{
    const u8 *b = p;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}
static u32 memories(void)
{
    u32 h = hash(ram, 65536, 2166136261u);
    h = hash(vram, 65536, h), h = hash(cram, 128, h), h = hash(vsram, 128, h);
    return hash(regs, 32, h);
}

/* ---- port/base */
void port_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); }
_Noreturn void port_exit(const char *why, int code)
{
#ifdef GEN_NATIVE_C
    gen_native_report();
#endif
    printf("exit: %s (%d)\n", why, code);
    fflush(NULL);
    _exit(code);
}
int session_replaying(void) { return 0; }
u32 port_addons_active_mask(void) { return 0; }
void port_addons_reset(void) {}

/* A state kept as (tag, bytes) records */
struct SaveStateOut { int unused; };
struct SaveStateIn { int unused; };
static struct { char tag[9]; u32 version, n; u8 *data; } parts[64];
static unsigned n_parts;
static u32 state_frame;
void save_state_provider(const SaveStateProvider *p) { provider = p; }
int save_state_block(SaveStateOut *o, const char *tag, u32 version, const void *data, u32 n)
{
    (void)o;
    if (n_parts == 64) return 0;
    strncpy(parts[n_parts].tag, tag, 8);
    parts[n_parts].version = version, parts[n_parts].n = n;
    parts[n_parts].data = malloc(n);
    memcpy(parts[n_parts++].data, data, n);
    return 1;
}
const u8 *save_state_find(const SaveStateIn *in, const char *tag, u32 version, u32 *n)
{
    (void)in;
    for (unsigned i = 0; i < n_parts; ++i)
        if (!strcmp(parts[i].tag, tag) && parts[i].version == version) return *n = parts[i].n, parts[i].data;
    return *n = 0, NULL;
}
u32 save_state_vblank(const SaveStateIn *in) { (void)in; return state_frame; }

/* ---- a sound board that steals a clock every line, so the budget's margin is in use */
struct GenAudio { int unused; };
static GenAudio the_board;
GenAudio *gen_audio_create(const u8 *r, u32 n, u8 *m, int pal, GenPcm sink, void *user)
{
    (void)r; (void)n; (void)m; (void)pal; (void)sink; (void)user;
    return &the_board;
}
void gen_audio_destroy(GenAudio *a) { (void)a; }
GenAudioStats gen_audio_stats(const GenAudio *a) { GenAudioStats s = {0}; (void)a; return s; }
u8 gen_audio_read(GenAudio *a, u32 at) { (void)a; (void)at; return 0; }
void gen_audio_write(GenAudio *a, u32 at, u8 v) { (void)a; (void)at; (void)v; }
u32 gen_audio_advance(GenAudio *a, u32 clocks) { (void)a; return clocks > 3000; }
void gen_audio_vblank(GenAudio *a, int accelerated) { (void)a; (void)accelerated; }
void gen_audio_mute(GenAudio *a, int m) { (void)a; (void)m; }
void gen_audio_mix_state(GenAudio *a, int64_t s[4], int load) { (void)a; if (!load) memset(s, 0, 32); }
void gen_audio_load_legacy_mix(GenAudio *a, const int64_t s[4]) { (void)a; (void)s; }
u32 gen_audio_state(GenAudio *a, void *d, u32 n, int load) { (void)a; (void)n; if (d && !load) *(u8 *)d = 1; return 1; }

/* ---- gen_host.c */
int genesis_open(u8 *memory)
{
    (void)memory;
#ifdef GEN_NATIVE_C /* the question gen_hook.c asks before it takes an instruction hook */
    printf("owned inside=%d outside=%d\n", gen_native_owns(FIXTURE_HOOK), gen_native_owns(0x240));
#endif
    return 1;
}
int genesis_begin(void) { return 1; }
int genesis_render(void) { return 1; }
void genesis_trace(u64 a, u64 b, u64 c, u64 d) { (void)a; (void)b; (void)c; (void)d; }
const char *genesis_save_dir(void) { return NULL; }
int genesis_temporary_save(void) { return 1; }
unsigned genesis_pad(int high) { return high ? 127 : 51; }
void genesis_sample(s16 l, s16 r) { (void)l; (void)r; }

void genesis_frame(const u32 *pixels, unsigned stride, unsigned w, unsigned h, unsigned frame)
{
    u32 picture = 2166136261u;
    for (unsigned y = 0; y < h; ++y) picture = hash(pixels + y*stride, w*4, picture);
    u32 cpu = hash(&m68k, offsetof(M68k, cyc), m68k.sr);
    fprintf(out, "%u %08x %08x %08x %08x\n", frame, cpu, m68k.cyc, memories(), picture);
    if (frame == save_at && !n_parts) {
        SaveStateOut o = {0};
        state_frame = frame;
        if (!provider->save(&o)) port_exit("save failed", 21);
    }
    if (frame == load_at && !loaded++) {
        SaveStateIn in = {0};
        int resets = fixture_resets;
        if (!provider->load(&in)) port_exit("load failed", 22);
        printf("reset calls=%d\n", fixture_resets - resets);
        fprintf(out, "loaded\n");
        return;
    }
    if (frame >= limit) {
        printf("init calls=%d pc=%x\n", fixture_inits, fixture_pc_at_init);
        fclose(out);
        port_exit("done", 0);
    }
}

/* fixture ROM LOG FRAMES [SAVE_AT LOAD_AT] */
int main(int argc, char **argv)
{
    if (argc < 4 || (out = fopen(argv[2], "wb")) == NULL) return 2;
    limit = (unsigned)atoi(argv[3]);
    if (argc > 5) save_at = (unsigned)atoi(argv[4]), load_at = (unsigned)atoi(argv[5]);
    return genesis_run(2, argv);
}
