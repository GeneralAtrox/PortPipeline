#include "gen_host.h"
#include "gen_hook.h"
#include "gen_fcap.h"
#include "port_addon.h"
#include "native_game.h"
#include "console.h"
#include "game_log.h"
#include "host.h"
#include "audio_frame.h"
#include "audio/stems.h"
#include "play_stats.h"
#include "save_state.h"
#include "pace.h"
#include "present.h"
#include "present_cpu.h"
#include "scene_dump.h"
#include "scene_host.h"
#include "scene_json.h"
#include "session.h"

#include <stdlib.h>
#include <string.h>

const PortConsole port_console = {
    "genesis", "Mega Drive", GEN_GAME, "Genesis port 1",
    320, 224, REGION & 64 ? 50 : 60, PORT_CONSOLE_FCAP | PORT_CONSOLE_SPEED | PORT_CONSOLE_STEP_SAFE, 0, NULL
};
const PortOptions port_console_options = {NULL, 0};
const PortOptions port_game_options = {NULL, 0};
const PortMenuItem *game_menu_extra(unsigned *count) { *count = 0; return NULL; }
const SceneField scene_fields[1] = {{0}};
const u32 scene_field_count = 0;
const char *const scene_task_keys[1] = {0};
const u32 scene_task_count = 0;
const SceneRule scene_rules[1] = {{0}};
const u32 scene_rule_count = 0;
const SceneCount scene_counts[1] = {{0}};
const u32 scene_count_count = 0;
const u32 scene_log_every = 0;
const char scene_root[] = "";

static u32 frames, limit, buttons, width, height;
static int catch_up = 1;
static u64 due;
static u8 *work_ram;
static const char *save_dir, *cart;
static AudioFrame audio;
static const char *wav;
static int live_replay, trace_audio, show_frame;
static unsigned pad_reads, speed, fast_until, posted;
static u64 next_post, start_us, live_start, max_wait, wait_base, window_start;
static const u32 crystal = REGION & 64 ? 53203424 : 53693175;
static const u32 clocks = (REGION & 64 ? 313u : 262u) * 3420u;
#ifndef PORT_BUILD_GIT
#define PORT_BUILD_GIT "unknown"
#define PORT_SOURCE_HASH "unknown"
#define PORT_DIRTY "true"
#endif
#define VERSION_JSON "{\"git_commit\":\"" PORT_BUILD_GIT "\",\"source_hash\":\"" PORT_SOURCE_HASH \
                     "\",\"dirty\":" PORT_DIRTY "}"
static s16 samples[1024][2]; /* 313 PAL lines produce at most 966 pairs. */
static u32 pairs;
static u64 energy;
static u32 picture[GEN_MAX_W * 448];

u32 port_vblank_count(void) { return frames; }
int port_extra_drawing(void) { return 0; }
const u8 *console_guest_ptr(u32 addr, u32 size)
{
    if (!work_ram || addr < 0xe00000 || addr > 0xffffff || size > 65536 - (addr & 65535)) return NULL;
    return work_ram + (addr & 65535);
}
u32 gen_host_audio(u32 *late) { u32 us; return *late = audio.late, audio.out ? audio_out_gaps(audio.out, &us) : 0; }
void console_replay_args(struct Json *j, int after)
{
    char path[MAX_PATH];
    if (!after && cart) json_f(j, " --rom \"%s\"", scene_full_path(cart, path, sizeof path));
}

int console_capture_bmp(const char *path)
{
    BITMAPFILEHEADER file = {0};
    BITMAPINFOHEADER info = {0};
    u8 row[GEN_MAX_W * 3] = {0};
    unsigned pitch = (width * 3 + 3) & ~3u;
    if (!width) return 0;
    FILE *out = port_fopen(path, "wb");
    if (!out) return 0;
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof file + sizeof info;
    file.bfSize = file.bfOffBits + pitch * height;
    info.biSize = sizeof info;
    info.biWidth = width;
    info.biHeight = height;
    info.biPlanes = 1;
    info.biBitCount = 24;
    int ok = fwrite(&file, sizeof file, 1, out) && fwrite(&info, sizeof info, 1, out);
    for (unsigned y = height; ok && y; --y) {
        for (unsigned x = 0; x < width; ++x)
            memcpy(row + 3*x, &picture[(y-1)*width+x], 3);
        ok = fwrite(row, pitch, 1, out) == 1;
    }
    return fclose(out) == 0 && ok;
}

void console_view(PortView *v) { cpu_present_view(v); }
void console_watch(u32 word, u32 tick) { (void)word; (void)tick; }
int console_poke(u32 addr, u8 value)
{
    if (!console_guest_ptr(addr, 1)) return 0;
    work_ram[addr & 65535] = value;
    return 1;
}
int console_lockstep_pad(HostPad *pad) { (void)pad; return 0; }
s32 console_lockstep_timer(s32 live) { return live; }
int console_lockstep_time(HostTime *t) { (void)t; return 0; }
#include "gen_session.h"
void console_pads_changed(void) {}
int console_check_image(const char *image) { (void)image; return PORT_EXIT_OTHER_GAME; }
int console_install(const char *image, const char *work, const char *assets)
{
    (void)image; (void)work; (void)assets;
    return -1; /* cartridge validation belongs to the regional launcher */
}
int console_present_option(const char *a, const char *v) { return fcap_option(a, v); }
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void) {}
int console_widens(void) { return gen_wide_enabled(); }
int extra_interp(void) { return 0; }
void extra_set_fps(unsigned fps) { cpu_present_set_fps(fps); }
unsigned extra_fps(void) { return cpu_present_fps(); }

const PortAction *console_actions(unsigned *count)
{
    static const PortAction actions[] = {
        {"up", "UP"}, {"down", "DOWN"}, {"left", "LEFT"}, {"right", "RIGHT"},
        {"b", "B"}, {"c", "X"}, {"a", "A"}, {"start", "START"}
    };
    *count = sizeof actions / sizeof actions[0];
    return actions;
}

static void poll_pad(void)
{
    int tag, index;
    ++pad_reads;
    HostPad pads[HOST_PADS] = {0};
    buttons = host_pads_read(pads) & 1 ? host_actions(&pads[0]) : 0;
    while (pg_native_menu_take(&tag, &index)) {
        int before = console_widens();
        if (port_addons_pick(tag, index) && before != console_widens() && !g_gfx.aspect_set) {
            gfx_lock();
            if (g_gfx.headless || host_fixed_clock()) gfx_set_aspect("16:9");
            else gfx_resize(g_gfx.out_w, g_gfx.out_h);
            gfx_unlock();
        }
    }
}

unsigned genesis_pad(int high)
{
    /* TH high selects directions/B/C, low selects up/down/A/Start. Active low. */
    return high ? 127 ^ (buttons & 63) : 51 ^ ((buttons & 3) | ((buttons >> 2) & 48));
}

const char *genesis_save_dir(void)
{
    /* The original positional play command stores cartridge RAM in its working directory. */
    if (!save_dir) return g_gfx.headless ? NULL : ".";
    if (*save_dir) CreateDirectoryA(save_dir, NULL);
    return save_dir;
}

int genesis_open(u8 *memory)
{
    work_ram = memory;
    port_addons_init(!g_gfx.headless && !host_fixed_clock() && !g_gfx.warp && input_live());
    if (!g_gfx.aspect_set && gen_wide_enabled() && (g_gfx.headless || host_fixed_clock()))
        gfx_set_aspect("16:9");
    if (!cpu_present_open()) return 0;
    if (live_replay && (!session_replaying() || host_fixed_clock() || g_gfx.warp)) {
        port_log("genesis: --live-replay requires --replay and the real clock\n");
        return 0;
    }
    int play = live_replay || (!g_gfx.headless && !g_gfx.warp && !host_fixed_clock() && !session_replaying() && input_live());
    if (live_replay) play_stats_option("--play-summary", "on");
    port_options_start(play);
    port_speed_allow(play);
    cpu_present_thread_start(play);
    if (!audio_frame_open(&audio, 48000, (double)crystal / clocks, play, wav)) return 0;
    if (live_replay && !audio.out) return 0;
    if (play) host_ticks(1000000);
    start_us = audio_out_now_ns() / 1000;
    poll_pad();
    return 1;
}

void genesis_sample(s16 left, s16 right)
{
    if ((audio.out || wav) && pairs < sizeof samples / sizeof samples[0]) {
        samples[pairs][0] = left;
        samples[pairs++][1] = right;
    }
}

/* The host's tick_hz field is integral. Pace live playback on the same
   crystal as the sound board so the nominal device ratio stays 1:1.
   Split seconds from fractions to avoid overflowing long sessions. */
static u64 frame_deadline(u64 now)
{
    u64 elapsed = now/1000000 * crystal + now%1000000 * crystal/1000000;
    u64 next = pace_next(&due, elapsed/clocks, catch_up) * clocks;
    return next/crystal * 1000000 + (next%crystal * 1000000 + crystal-1)/crystal;
}

static void pace_frame(void)
{
    if (port_game_speed_paced() != 100 || (session_replaying() && !live_replay)) {
        due = 0;
        pace_next_tick(port_console.tick_hz, NULL);
        return;
    }
    port_speed_gen();
    u64 now = host_ticks(1000000);
    if (!due) live_start = window_start = now;
    u64 deadline = live_start + frame_deadline(now - live_start);
    if (now < deadline) pace_wait_us(deadline - now);
    host_tick_real();
}

#include "gen_fields.h"

int genesis_begin(void)
{
    speed = frames < fast_until ? PORT_SPEED_FREE : port_speed();
    u64 now = audio_out_now_ns() / 1000;
    show_frame = speed != PORT_SPEED_FREE || now >= next_post || frames + 1 == limit;
    fcap_poll_frame(frames + 1);
    if (g_fcap_on) show_frame = 1;
    if (field_list) show_frame = sample_field();
    if (show_frame) {
        unsigned fps = cpu_present_fps();
        next_post = now + 1000000 / (fps && fps < 144 ? fps : 144);
    }
    if (fast_until && frames == fast_until) {
        port_log("fast forward: %u frames %.3f fps, %u posts\n", frames,
                 frames * 1e6 / (double)(now - start_us + 1), posted);
        if (g_play_stats > 0) {
            gfx_lock();
            play_stats_restart();
            gfx_unlock();
        }
    }
    return speed == PORT_SPEED_FREE && !wav;
}

int genesis_render(void) { return show_frame; }
void genesis_trace(u64 irq, u64 fm, u64 dac, u64 bank)
{
    if (trace_audio) port_log("board: %u irq=%llu fm=%llu dac=%llu bank=%llu\n", frames+1, irq, fm, dac, bank);
}

static void context_wait(u64 now, int end)
{
    unsigned n;
    u64 us;
    gfx_lock_waits(&n, &us);
    if (now - window_start >= 5000000 || end) {
        if (us - wait_base > max_wait) max_wait = us - wait_base;
        wait_base = us;
        window_start = now;
    }
    if (end)
        port_log("live av: ticks=%u pad_reads=%u wall_us=%llu wait_us=%llu worst_5s_us=%llu crystal=%.7f\n",
                 frames - fast_until, pad_reads, now - live_start, us, max_wait, (double)crystal / clocks);
}

void genesis_frame(const u32 *pixels, unsigned stride, unsigned w, unsigned h, unsigned frame)
{
    frames = frame;
    audio_frame_push(&audio, samples, pairs, speed, port_game_speed() != 100);
    for (u32 i = 0; i < pairs; ++i) energy += abs(samples[i][0]) + abs(samples[i][1]);
    pairs = 0;
    if (show_frame) {
        width = w;
        height = h;
        for (unsigned y = 0; y < h; ++y)
            memcpy(picture + y*w, pixels + y*stride, w * sizeof(u32));
        cpu_present_post_wide(picture, w, h, frame, w > 320 ? 320 : w);
        ++posted;
    } else gfx_pump();
    if (field_list) record_field(frame, w, h);
    port_menu_pick_poll(frame);
    if (g_fcap_on) gen_fcap_frame(picture, width, height);
    scene_dump_poll(frame);
    save_state_tick(frame);
    if (save_state_poll()) {
        frames = genesis_restored();
        audio_frame_push(&audio, samples, 0, 1, 1);
        due = live_start = 0;
    }
    play_stats_wait(1);
    if (host_fixed_clock()) host_virt_to_tick();
    else if (!g_gfx.warp && speed == 1) pace_frame();
    else {
        due = live_start = 0;
        if (!g_gfx.warp && speed != PORT_SPEED_FREE) {
            pace_wait_us(1000000u / port_console.tick_hz / speed);
            host_tick_real();
        }
    }
    play_stats_wait(0);
    if (live_replay && live_start) context_wait(host_ticks(1000000), limit && frame >= limit);
    if (limit && frames >= limit) port_exit("frame limit reached", 0);
    poll_pad();
}

_Noreturn void port_exit(const char *why, int code)
{
    static int exiting;
    if (!exiting) {
        exiting = 1;
        port_addons_shutdown();
        if (!audio_frame_close(&audio)) code = 1;
        gfx_lock();
        cpu_present_report();
        play_stats_report();
        gfx_unlock();
        port_log("genesis: %s (%d), %u frames, %llu stereo pairs submitted, energy %llu\n",
                 why, code, frames, audio.submitted, energy);
        game_log_end(why, code, code != 0);
        port_log_flush();
        host_stopped(why, code, HOST_STOPPED_AUTO);
    }
    exit(code);
}

int port_main(int argc, char **argv)
{
    const char *log = "genesis.log";
    register_genesis_stems();
    host_set_args(argc, argv), gen_telemetry_begin();
    for (int i = 1, used; i < argc; i += used) {
        const char *a = argv[i], *v = i+1 < argc ? argv[i+1] : NULL;
        if (!strcmp(a, "--version-json")) { puts(VERSION_JSON); return 0; }
        if (!strcmp(a, "--live-replay")) {
            live_replay = used = 1;
            if (v && *v != '-') {
                input_live_option("--replay", v);
                used = session_option("--replay", v);
            }
            continue;
        }
        if (!strcmp(a, "--trace-audio")) { trace_audio = used = 1; continue; }
        if (v && !strcmp(a, "--catch-up")) catch_up = strcmp(v, "off") != 0;
        used = audio_stems_option(a, v);
        if (!used) used = port_addons_option(a, v);
        if (used < 0) return 2;
        if (used || (used = input_live_option(a, v))) continue;
        if (v && !strcmp(a, "--menu-pick") && strcspn(v, "0123456789")) {
            char pick[256];
            snprintf(pick, sizeof pick, "1:%s", v);
            used = port_menu_pick_option(a, pick);
            continue;
        }
        used = 2;
        if (v && !strcmp(a, "--temporary-save")) temporary_save = atoi(v) != 0;
        else if (v && !strcmp(a, "--check-fields")) field_list = v;
        else if (v && !strcmp(a, "--rom")) cart = v;
        else if (v && !strcmp(a, "--wav")) wav = v;
        else if (v && !strcmp(a, "--fast-until")) fast_until = (u32)strtoul(v, NULL, 10);
        else if (v && !strcmp(a, "--log")) log = v;
        else if (v && !strcmp(a, "--frames")) limit = (u32)strtoul(v, NULL, 10);
        else if (v && !strcmp(a, "--save-dir")) save_dir = v;
        else if (v && !strcmp(a, "--fixed-clock")) host_set_fixed_clock(atoi(v) != 0);
        else if (!(used = port_menu_pick_option(a, v)) && !(used = input_option(a, v)) &&
                 !(used = session_option(a, v)) && !(used = game_log_option(a, v)) &&
                 !(used = scene_dump_option(a, v)) && !(used = cpu_present_option(a, v)) &&
                 !(used = port_speed_option(a, v)) && !(used = pace_option(a, v)) &&
                 !(used = save_state_test_option(a, v)) && !(used = play_stats_option(a, v))) {
            if (!cart && i == argc-1 && a[0] != '-') cart = a;
            used = 1;
        }
    }
    if (audio_stems_finish() || port_addons_list_requested()) return 0;
    configure_genesis_stems();
    port_log_open(log);
    port_log("build: %s\n", VERSION_JSON);
    game_log_start();
    host_phangrade_start();
    port_twin_start(NULL);
    if (!cart) port_exit("missing cartridge", 2);
    char *args[] = {argv[0], (char *)cart, NULL};
    int code = genesis_run(2, args);
    port_exit("Genesis stopped", code);
}
