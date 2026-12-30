/* The sound output: at each vertical blank the AICA (aica.c) mixes the 44,100 Hz the chip runs at over the console's
 * NTSC blank (aica_vblank_frames: 735.735 frames as 735 or 736), so its voices, read positions and CD tracks move with
 * the game's tick as on the console, the same every run under --fixed-clock. The host's tick is 1/60 s, so the device
 * stream plays those frames 1.001 times as fast (44,144 a second) and never runs ahead of the device. In real-clock
 * play a slow scene (the game ticking at half the blanks) would starve the device, so tick_realtime keeps the mix
 * ahead of the clock by the longest recent gap between ticks, counts the underruns and logs them every 10 s.
 * The frames go to the base's output (base/audio_out.c) and to --audio-dump FILE.wav. The device is off by
 * default in --headless and --fixed-clock runs (automated ones; --fast-until's is on, silent until real time);
 * --audio on|off decides otherwise. --volume 0..100 scales the device's output only. For the audio check
 * (tools/audio_check.py): --audio-keys FILE logs each voice start, "K frame voice level dipan step frames", and key off,
 * "F frame voice 0 0 0 0", frame counted as the dump's; --audio-cd off leaves the CD out of the mix (the drive still
 * plays), so the dump holds the voices alone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "audio_out.h"
#include "dc_host.h"
#include "qa_export.h"
#include "dc_qa_snapshot.h"
#include "aica.h"
#include "audio_stems.h"
#include "gfx.h"
#include "dc_rewind.h"
#include "dc_mix.h"
#include "dc_net.h"
#include "netplay.h"
#include "media/media.h"
#include "prof.h"
#include "session.h"
#include "path_utf8.h"

#define TICK_BYTES (AICA_VBLANK_MAX_FRAMES * 4u)
#define QUEUE_MAX (8u * TICK_BYTES) /* ~133 ms queued: further ticks are dropped until the device catches up */
#define OUT_RATE ((double)AICA_RATE * PORT_VBLANK_HZ * 1001.0 / 60000.0) /* frames the device takes a second */
/* A stopped presenter or scrub pause says nothing about steady mixer
 * demand. Limit speculative guest time to four blanks even in a slow scene. */
#define LOOKAHEAD_MAX (4.0 * AICA_VBLANK_MAX_FRAMES)
#define BASE_HEADROOM (2u * AICA_VBLANK_MAX_FRAMES) /* two ticks, 33 ms */
/* A title with longer render stalls may request another two ticks. Only
 * the real-time output queue changes. The fixed clock keeps its old lead. */
extern const int dc_extended_audio_lead;
const int dc_extended_audio_lead_default = 0;
#pragma comment(linker, "/alternatename:_dc_extended_audio_lead=_dc_extended_audio_lead_default")
static u32 headroom(void)
{
    /* Giga Wing stage 5 can leave 52 ms between puts. Use the four-blank
     * real-time lead for this title as well, without advancing the fixed clock. */
    int extended = dc_extended_audio_lead || !strcmp(PORT_GAME_ID, "GigaWing");
    return extended ? 2u * BASE_HEADROOM : BASE_HEADROOM;
}
static const s16 silence[2 * 2 * BASE_HEADROOM] = {0};
#define QUEUE_HARD (LOOKAHEAD_MAX * 1.5 * 4u + 4 * TICK_BYTES) /* bytes: the stream's own limit */
#define SLOW_SCENE_GAP (1.5 / PORT_VBLANK_HZ) /* a mean gap over this is a slow scene: 40 blanks a second */
#define LONG_GAP (2.0 / PORT_VBLANK_HZ)
#define LONG_GAPS_SLOW 1.5 /* two long gaps inside about a second are a slow scene too; one is a spike, which must not raise the mix */
#define MIX_BUDGET_NS 6000000u /* the most a tick spends mixing ahead: a dear mix must cost a gap, not the game's time */

static int g_device = -1; /* --audio: -1 the default, 0 off, 1 on */
static const char *g_dump_path, *g_keys_path;
/* Win32 file calls, not the CRT's: the watchdog suspends the game thread mid-tick, and the CRT's exit flush would
 * wait for the stream lock it holds. */
static HANDLE g_dump = INVALID_HANDLE_VALUE, g_keys = INVALID_HANDLE_VALUE;
static u32 g_dump_bytes;
static AudioOut *g_stream;
static int g_started, g_deferred;
#include "dc_rewind_region.h"
static u64 g_ticks; /* vertical blanks mixed */
static int g_tick_task; /* the mix is in the blank's task table: saved and restored with that table */
#pragma data_seg()
#pragma bss_seg()
/* The output counts underruns at the device, including time spent in a host capture. */
static u64 g_t0, g_last_tick, g_win_t0;
static u32 g_underruns, g_missing_us, g_win_ticks;
static double g_peak_gap, g_mean_gap, g_long_gaps, g_win_gap;
static int g_ahead = 1; /* --audio-ahead off: the old fixed queue, for comparing underruns */

u32 gfx_audio_gaps(void) { return g_stream ? audio_out_gaps(g_stream, NULL) : 0u; }

int audio_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--audio") && value) {
        g_device = strcmp(value, "off") != 0;
        return 2;
    }
    if (!strcmp(arg, "--volume") && value) {
        audio_set_volume(atoi(value), 0);
        return 2;
    }
    if (!strcmp(arg, "--audio-dump") && value) {
        g_dump_path = value;
        return 2;
    }
    if (!strcmp(arg, "--audio-cd") && value) {
        aica_cd_mute(!strcmp(value, "off"));
        return 2;
    }
    if (!strcmp(arg, "--audio-catchup") && value) {
        aica_catchup(strcmp(value, "off") != 0);
        return 2;
    }
    if (!strcmp(arg, "--audio-ahead") && value) {
        g_ahead = strcmp(value, "off") != 0;
        return 2;
    }
    if (!strcmp(arg, "--audio-keys") && value) {
        g_keys_path = value;
        return 2;
    }
    return 0;
}

static void put32(u8 *p, u32 v)
{
    for (int i = 0; i < 4; i++) p[i] = (u8)(v >> (8 * i));
}

/* The WAV header for the bytes written so far, rewritten each tick so the file is whole when the run ends. */
static void dump_header(void)
{
    u8 h[44];
    memcpy(h, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\0\0\0\0\0\0\0\0\x04\0\x10\0data\0\0\0\0", 44);
    put32(h + 4, 36u + g_dump_bytes);
    put32(h + 24, AICA_RATE);
    put32(h + 28, AICA_RATE * 4u);
    put32(h + 40, g_dump_bytes);
    DWORD put;
    SetFilePointer(g_dump, 0, NULL, FILE_BEGIN);
    WriteFile(g_dump, h, sizeof h, &put, NULL);
    SetFilePointer(g_dump, 0, NULL, FILE_END);
}

static void open_device(void)
{
    u32 initial = !host_fixed_clock() && g_ahead ? headroom() : BASE_HEADROOM;
    g_stream = (dc_host.audio_open ? dc_host.audio_open : audio_out_open)(AICA_RATE);
    if (!g_stream) return;
    audio_out_put(g_stream, silence, initial * 4u);
    g_t0 = g_win_t0 = audio_out_now_ns();
    audio_out_ratio(g_stream, (float)(PORT_VBLANK_HZ * 1001u) / 60000.0f); /* blanks to ticks */
    audio_out_start(g_stream);
}

/* One blank's mix: the voices, the CD and the decoders move on by n frames. */
static u32 mix_chunk(s16 *frames)
{
    u32 n = aica_vblank_frames(g_ticks++);
    u64 pt = prof_begin(PROF_AUDIO);
    aica_mix(frames, n);
    prof_end(pt);
    pt = prof_begin(PROF_MEDIA);
#if PORT_AICA_ARM
    /* media_mix saturates into s16. Decode separately so a loud ADX
     * transient plus a voice can still be limited before narrowing. */
    static s16 media[2 * AICA_VBLANK_MAX_FRAMES];
    memset(media, 0, n * 2u * sizeof *media);
    media_mix(media, n);
    for (u32 i = 0; i < 2u * n; i += 2) {
        if (!media[i] && !media[i + 1]) continue;
        float l = (float)frames[i] + media[i], r = (float)frames[i + 1] + media[i + 1];
        dc_limit_stereo(&l, &r);
        frames[i] = (s16)l;
        frames[i + 1] = (s16)r;
    }
#else
    media_mix(frames, n);
#endif
    prof_end(pt);
    float master = audio_stem_gain(AUDIO_MASTER);
    if (master != 1.0f) {
        for (u32 i = 0; i < n * 2u; i++) {
            float v = frames[i] * master;
            frames[i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    if (qa_audio_on) qa_export_pcm(frames, n, AICA_RATE);
    aica_next_frames(aica_vblank_frames(g_ticks));
    if (g_dump != INVALID_HANDLE_VALUE && !dc_net_silent()) {
        DWORD put;
        WriteFile(g_dump, frames, n * 4u, &put, NULL);
        g_dump_bytes += n * 4u;
        dump_header();
    }
    return n;
}

static void put_chunk(const s16 *frames, u32 n)
{
    audio_out_put(g_stream, frames, n * 4u);
}

/* Track the real SDL queue, including resampler drift, instead of extrapolating from
 * startup time. Steer gently around two blanks of lead before each put. A half-blank
 * dead band avoids adding an entire mix for ordinary device-buffer jitter. Sustained
 * slow scenes still get extra chip time, recorded for deterministic replay. */
static void tick_realtime(s16 *frames, u32 n)
{
    u64 now = audio_out_now_ns();
    double gap = g_last_tick ? (double)(now - g_last_tick) / 1e9 : 0.0;
    g_last_tick = now;
    if (gap > g_win_gap) g_win_gap = gap;
    if (gap > 8.0 / PORT_VBLANK_HZ) {
        g_peak_gap = g_mean_gap = g_long_gaps = 0.0;
        gap = 0.0;
    }
    g_peak_gap = gap > g_peak_gap * 0.985 ? gap : g_peak_gap * 0.985;
    g_mean_gap += (gap - g_mean_gap) * 0.02;
    g_long_gaps += (gap > LONG_GAP ? 1.0 : 0.0) - g_long_gaps * 0.01;
    double look = g_ahead && (g_mean_gap > SLOW_SCENE_GAP || g_long_gaps > LONG_GAPS_SLOW) ? g_peak_gap * 1.25 * OUT_RATE : 0.0;
    u32 lead = g_ahead ? headroom() : BASE_HEADROOM;
    look = look < lead ? lead : look > LOOKAHEAD_MAX ? LOOKAHEAD_MAX : look;
    u32 queued = audio_out_queued(g_stream);
    double backlog = queued / 4u;
    if (g_ahead) (dc_host.audio_steer ? dc_host.audio_steer : audio_out_steer)(g_stream, queued / 4u, (u32)look);
    if (g_ahead ? backlog <= look + 3.0 * AICA_VBLANK_MAX_FRAMES && queued < (u32)QUEUE_HARD : queued < QUEUE_MAX) {
        put_chunk(frames, n);
        backlog += n;
    }
    int extra = 0;
    for (; g_ahead && backlog + 0.5 * AICA_VBLANK_MAX_FRAMES < look && extra < 64 && audio_out_now_ns() - now < MIX_BUDGET_NS; extra++) {
        n = mix_chunk(frames);
        put_chunk(frames, n);
        backlog += n;
    }
    session_mix_ahead((u32)extra); /* the game sees the voices move on, so a replay mixes these too */
    g_win_ticks++;
    if (now - g_win_t0 >= 10000000000ull) {
        double secs = (double)(now - g_win_t0) / 1e9;
        u32 missing, gaps = audio_out_gaps(g_stream, &missing);
        port_log("audio: %.1f s: %.1f blanks/s, %u underruns (%.0f ms silent), longest tick gap %.0f ms, look-ahead %.0f ms, total %u underruns (%.0f ms), queued %.1f ms\n",
                 secs, g_win_ticks / secs, gaps - g_underruns, (missing - g_missing_us) / 1000.0,
                 g_win_gap * 1000.0, look * 1000.0 / OUT_RATE, gaps, missing / 1000.0, queued * 250.0 / OUT_RATE);
        g_win_t0 = now, g_win_ticks = 0, g_underruns = gaps, g_missing_us = missing, g_win_gap = 0;
    }
}

void dc_audio_restored(void)
{
    if (g_stream) audio_out_clear(g_stream);
    g_t0 = g_last_tick = 0;
    g_mean_gap = g_peak_gap = g_long_gaps = 0;
}

static void tick(void *arg)
{
    static s16 frames[2 * AICA_VBLANK_MAX_FRAMES];
    (void)arg;
    if (dc_snapshot_requested) dc_snapshot_before_mix();
    u32 n = mix_chunk(frames), ahead = session_mix_ahead_replayed();
    if (ahead) { /* a replay: the recorded run mixed these ahead of its clock here */
        session_mix_ahead(ahead);
        for (u32 i = 0; i < ahead; i++) {
            u32 m = mix_chunk(frames);
            if (g_stream && audio_out_queued(g_stream) < QUEUE_MAX) put_chunk(frames, m);
        }
    }
    if (dc_net_silent()) return;
    if (g_deferred && (!host_fixed_clock() || np_current())) {
        g_deferred = 0;
        open_device();
    }
    if (!g_stream) return;
    if (host_fixed_clock() && host_fast_until()) {
        if (g_t0) dc_audio_restored();
        return;
    }
    if (host_fixed_clock()) { /* deterministic runs: the audio moves only with the game's blanks */
        NpSession *room = np_current();
        if (room && np_catching_up(room)) return;
        /* A room restores guest time, but the device still consumes real
         * time. Prime after the restart and steer the device only. Mixing
         * extra AICA ticks to refill it would change the peers' state. */
        u32 queued = audio_out_queued(g_stream);
        if (room && g_ahead) {
            u32 lead = 2u * BASE_HEADROOM;
            if (!g_t0) {
                put_chunk(silence, lead);
                queued += lead * 4u;
                g_t0 = audio_out_now_ns();
            }
            (dc_host.audio_steer ? dc_host.audio_steer : audio_out_steer)(g_stream, queued / 4u, lead);
        }
        if (queued < QUEUE_MAX) put_chunk(frames, n);
        return;
    }
    /* The guest still mixed exactly one blank. Discard device backlog and
     * re-prime at release without advancing AICA by the muted interval. */
    if (port_speed_rate() > 1u) {
        if (g_t0) dc_audio_restored();
        return;
    }
    if (!g_t0) {
        g_t0 = audio_out_now_ns();
        if (!g_win_ticks) g_win_t0 = g_t0;
        put_chunk(silence, g_ahead ? headroom() : BASE_HEADROOM);
    }
    tick_realtime(frames, n);
}

static void key_log(u32 v, u64 frame, int on, u32 level, u32 pan, u32 step, u32 frames)
{
    char line[96];
    int n = snprintf(line, sizeof line, "%c %llu %u %u %u %u %u\n", on ? 'K' : 'F', (unsigned long long)frame, v,
                     level, pan, step, frames);
    DWORD put;
    WriteFile(g_keys, line, (DWORD)n, &put, NULL);
}

void audio_start(void)
{
    if (g_started) {
        /* Rolling back across the first sound also restores the task table
         * without the mix. The device stays open, so only reattach the task. */
        if (!g_tick_task) g_tick_task = 1, port_add_vblank_task(tick, NULL);
        return;
    }
    if (!np_current()) dc_rewind_barrier();
    g_started = 1;
    if (g_device < 0) g_device = !g_gfx.headless && (!host_fixed_clock() || host_fast_until());
    /* Prime playback at the first live tick, after any silent pre-roll. Otherwise the
     * initial silence drains while the guest boots, before its first audio tick. */
    g_deferred = g_device && (!host_fixed_clock() || host_fast_until());
    if (g_device && !g_deferred) open_device();
    if (g_dump_path) {
        g_dump = port_create_file(g_dump_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                             NULL);
        if (g_dump == INVALID_HANDLE_VALUE) port_log("audio: cannot write %s\n", g_dump_path);
        else dump_header();
    }
    if (g_keys_path) {
        g_keys = port_create_file(g_keys_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                             NULL);
        if (g_keys != INVALID_HANDLE_VALUE) aica_key_log(key_log);
    }
    port_log("audio: %u Hz stereo, mixed at each vertical blank; output %s%s%s\n", AICA_RATE,
             g_stream ? "to the default device" : g_deferred ? "at the first real-time tick" : "off", g_dump != INVALID_HANDLE_VALUE ? ", dumped to " : "",
             g_dump != INVALID_HANDLE_VALUE ? g_dump_path : "");
    g_tick_task = 1;
    port_add_vblank_task(tick, NULL);
}
