#include "gba_port.h"
#include "gba_capture.h"
#include "gba_state.h"
#include "save_state.h"
#include "frame_capture.h"
#include "game_log.h"
#include "host.h"
#include "perf.h"
#include "play_stats.h"
#include "qa_step.h"
#include "present.h"
#include "present_cpu.h"
#include "scene_dump.h"
#include "session.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>

#include "gba_wav.h"

Gba gba_machine;
static uint8_t *s_rom;
static AudioOut *s_audio;
static int16_t s_samples[1024][2];
static unsigned s_count, s_limit;
static int s_exiting, s_preserve_video, s_audio_active;
static u64 s_last_post_us;
static const char *s_wav_path;
static const char *s_frames_path;
static FILE *s_frames;
static uint64_t s_perf_freq, s_run_start, s_frame_start, s_frame_end, s_cpu_ticks, s_ppu_ticks;
static unsigned s_timed_frames;

static uint64_t real_counter(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (uint64_t)now.QuadPart;
}

static void frame_timing(unsigned frame)
{
    s_frame_end = real_counter();
    uint64_t ppu = gba_machine.ppu_ticks;
    uint64_t cpu = s_frame_end - s_frame_start - ppu;
    gba_machine.ppu_ticks = 0;
    if (frame < g_perf_from) return;
    const u32 us[] = {(u32)(cpu * 1000000u / s_perf_freq), (u32)(ppu * 1000000u / s_perf_freq)};
    if (g_play_stats < 0) ++g_perf_tick;
    perf_tick(us);
    s_cpu_ticks += cpu;
    s_ppu_ticks += ppu;
    ++s_timed_frames;
}

unsigned gba_audio_gaps(void)
{
    u32 missing;
    return s_audio ? audio_out_gaps(s_audio, &missing) : 0;
}

static void audio_sample(void *user, int16_t left, int16_t right)
{
    (void)user;
    if (s_count < sizeof s_samples / sizeof s_samples[0]) {
        s_samples[s_count][0] = left;
        s_samples[s_count][1] = right;
        ++s_count;
    }
}

static void input_frame(void)
{
    HostPad pads[HOST_PADS] = {0};
    if (host_pads_read(pads) & 1u) gba_keys(&gba_machine, host_actions(&pads[0]));
    else gba_keys(&gba_machine, 0);
}

void gba_host_frame(void)
{
    unsigned frame = gba_machine.frames;
    unsigned speed = port_speed();
    int audible = speed == 1 && port_game_speed() == 100;
    int fast_video = speed > 1 && !s_preserve_video && !session_replaying();
    int rendered = !gba_machine.skip_video;
    if (s_perf_freq) frame_timing(frame);
    gba_capture_end(&gba_machine);
    if (s_frames && fwrite(gba_machine.rgba, sizeof gba_machine.rgba, 1, s_frames) != 1)
        port_exit("GBA frame dump write failed", PORT_EXIT_DISC);
    if (s_audio) {
        if (audible && s_count)
            audio_out_put(s_audio, s_samples, s_count * (u32)sizeof s_samples[0]);
        if (!audible && s_audio_active)
            audio_out_rest(s_audio);
        s_audio_active = audible;
    }
    if (!gba_wav_append(s_samples, s_count)) port_exit("GBA WAV write failed", PORT_EXIT_DISC);
    s_count = 0;
    if (rendered) {
        gba_video_post();
        scene_dump_poll(frame);
    }
    gba_state_frame(frame);
    qa_step_vblank(); /* --step-ipc: a step may end at this blank, rendered or not */
    if (!(frame % 60) && !session_replaying()) gba_save_flush(&gba_machine);
    if (s_limit && frame >= s_limit) port_exit("frame limit reached", PORT_EXIT_OK);

    play_stats_wait(1);
    if (host_fixed_clock()) host_virt_to_tick();
    else if (!g_gfx.warp && speed == 1) pace_next_tick(port_console.tick_hz, NULL);
    else if (!g_gfx.warp && speed != PORT_SPEED_FREE) {
        pace_wait_us(16743u / speed);
        host_tick_real();
    }
    play_stats_wait(0);
    input_frame();
    fcap_poll_frame(frame + 1);
    gba_capture_begin(&gba_machine);
    gba_machine.skip_video = 0;
    if (fast_video && !g_fcap_on) {
        u64 now = host_ticks(1000000u);
        if (rendered) s_last_post_us = now;
        gba_machine.skip_video = now - s_last_post_us < 16000u;
    }
    gba_machine.audio = s_wav_path || (s_audio && (audible || !fast_video)) ? audio_sample : NULL;
    if (s_perf_freq) s_frame_start = real_counter();
}

static GbaSave save_type(const uint8_t *rom, size_t size)
{
    static const struct { const char *text; GbaSave type; } ids[] = {
        {"FLASH1M_V", GBA_FLASH128}, {"FLASH512_V", GBA_FLASH64}, {"FLASH_V", GBA_FLASH64},
        {"EEPROM_V", GBA_EEPROM}, {"SRAM_V", GBA_SRAM}, {"SRAM_F_V", GBA_SRAM}
    };
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; ++i) {
        size_t len = strlen(ids[i].text);
        if (len > size) continue;
        for (size_t at = 0; at <= size - len; ++at)
            if (rom[at] == (uint8_t)ids[i].text[0] && !memcmp(rom + at, ids[i].text, len))
                return ids[i].type;
    }
    return GBA_SAVE_NONE;
}

static uint8_t *load_rom(const char *path, size_t *size)
{
    FILE *f = path ? port_fopen(path, "rb") : NULL;
    long bytes;
    uint8_t *data = NULL;
    if (!f) return NULL;
    bytes = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (bytes >= 192 && bytes <= 0x2000000L && !fseek(f, 0, SEEK_SET)) {
        *size = (size_t)bytes;
        data = malloc(*size);
        if (data && fread(data, 1, *size, f) != *size) {
            free(data);
            data = NULL;
        }
    }
    fclose(f);
    return data;
}

_Noreturn void port_exit(const char *why, int code)
{
    if (!s_exiting) {
        s_exiting = 1;
        if (!session_replaying()) gba_save_flush(&gba_machine);
        if (s_audio) audio_out_close(s_audio);
        if (!gba_wav_close() && !code) {
            why = "GBA WAV finalization failed";
            code = PORT_EXIT_DISC;
        }
        if (s_frames && fclose(s_frames) && !code) {
            why = "GBA frame dump finalization failed";
            code = PORT_EXIT_DISC;
        }
        if (s_timed_frames) {
            double ms = 1000.0 / ((double)s_perf_freq * s_timed_frames);
            double fps = (double)s_perf_freq * gba_machine.frames / (double)(s_frame_end - s_run_start);
            port_log("gba perf: %u timed frames, %.6f guest fps, %.6f CPU-side ms/frame, %.6f PPU ms/frame\n",
                     s_timed_frames, fps, (double)s_cpu_ticks * ms, (double)s_ppu_ticks * ms);
        }
        play_stats_report();
        port_log("gba: %s (%d), %u frames\n", why, code, gba_machine.frames);
        game_log_end(why, code, code != 0);
        port_log_flush();
        host_stopped(why, code, HOST_STOPPED_AUTO);
    }
    exit(code);
}

static int own_option(const char *a, const char *v, const char **rom, const char **log)
{
    if (!v) return 0;
    if (!strcmp(a, "--rom")) *rom = v;
    else if (!strcmp(a, "--audio-dump")) s_wav_path = v;
    else if (!strcmp(a, "--gba-frame-dump")) s_frames_path = v;
    else if (!strcmp(a, "--log")) *log = v;
    else if (!strcmp(a, "--frames")) s_limit = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--save-dir")) host_set_save_dir(v);
    else if (!strcmp(a, "--fixed-clock")) host_set_fixed_clock(atoi(v) != 0);
    else return 0;
    return 2;
}

static int64_t cartridge_clock(void)
{
    HostTime now;
    struct tm date = {0};
    host_local_time(&now);
    date.tm_year = now.year - 1900;
    date.tm_mon = now.month - 1;
    date.tm_mday = now.day;
    date.tm_hour = now.hour;
    date.tm_min = now.minute;
    date.tm_sec = now.second;
    return _mkgmtime64(&date);
}

int port_main(int argc, char **argv)
{
    static char save_name[32];
    const char *rom = NULL, *log = "gba_port.log";
    size_t bytes = 0;
    int play;
    host_set_args(argc, argv);
    gba_telemetry_begin();
    for (int i = 1, used; i < argc; i += used) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if ((used = input_live_option(a, v)) == 0 && (used = own_option(a, v, &rom, &log)) == 0 &&
            (used = input_option(a, v)) == 0 && (used = session_option(a, v)) == 0 &&
            (used = game_log_option(a, v)) == 0 && (used = scene_dump_option(a, v)) == 0 &&
            (used = cpu_present_option(a, v)) == 0 && (used = fcap_option(a, v)) == 0 &&
            (used = save_state_test_option(a, v)) == 0 && (used = port_speed_option(a, v)) == 0 && (used = pace_option(a, v)) == 0 &&
            (used = play_stats_option(a, v)) == 0)
            used = 1;
    }
    port_log_open(log);
    game_log_start();
    host_phangrade_start();
    port_twin_start(NULL);
    s_rom = load_rom(rom, &bytes);
    if (!s_rom) port_exit("missing or unreadable --rom image", PORT_EXIT_DISC);
    {
        uint32_t code = gba_le32(s_rom + 0xac);
        sprintf_s(save_name, sizeof save_name, "gba-%08x.sav", code);
    }
    gba_init(&gba_machine, s_rom, bytes, save_type(s_rom, bytes), save_name);
    gba_machine.rtc_clock = cartridge_clock;
    gba_state_register();
    if (!gba_video_open()) port_exit("GBA video initialization failed", PORT_EXIT_DISC);
    play = !g_gfx.headless && !g_gfx.warp && !host_fixed_clock() && !session_replaying() && input_live();
    s_preserve_video = s_frames_path || host_arg("--fcap-pack") || host_arg("--dump-frames") || host_arg("--scene-dump-at") ||
                       host_arg("--stop-at") || host_arg("--watch-ram") || host_arg("--poke-ram");
    port_options_start(play);
    /* The base's scripted speed test can exercise the same path with no devices. */
    port_speed_allow(play || (g_gfx.headless && host_arg("--fast-forward-test")));
    cpu_present_thread_start(play);
    if (s_wav_path) {
        if (!gba_wav_open(s_wav_path)) port_exit("GBA WAV open failed", PORT_EXIT_DISC);
        gba_machine.audio = audio_sample;
    }
    if (s_frames_path && (s_frames = port_fopen(s_frames_path, "wb")) == NULL)
        port_exit("GBA frame dump open failed", PORT_EXIT_DISC);
    if (play) {
        s_audio = audio_out_open(GBA_AUDIO_RATE);
        if (s_audio) {
            gba_machine.audio = audio_sample;
            audio_out_start(s_audio);
            s_audio_active = 1;
        }
    }
    play_stats_wait(0);
    input_frame();
    fcap_poll_frame(1);
    gba_capture_begin(&gba_machine);
    if (g_perf_frames || g_perf_on) {
        static const char *const parts[] = {"cpu_side_us", "ppu_us"};
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        s_perf_freq = (uint64_t)freq.QuadPart;
        gba_machine.ppu_clock = real_counter;
        perf_parts(parts, 2);
        if (g_perf_on) perf_thread(PERF_GAME);
        s_run_start = s_frame_start = real_counter();
    }
    gba_cpu_run();
    port_exit("GBA CPU stopped", PORT_EXIT_HALTED);
}
