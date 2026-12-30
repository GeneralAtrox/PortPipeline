// The program's entry, after Lodoss's main.cpp and desktop_application (MIT, the user's own): install the crash
// reporter, prepare the data folder, then hand the kit's start-up (runtime/main.c port_main) one argument list:
//   port.exe, the defaults, the saved settings, the command line
// The kit parses it in order and a later option wins, so the command line overrides the settings, which override the
// defaults. A scripted run (--fixed-clock other than 0, or --headless) reads no settings and gets no defaults, so
// its result depends on its command line alone; --settings none leaves out the saved settings of a play run. A play
// run's defaults include native tick presentation,
// a frame-rate cap of 144 (--fps 144; the menu's None, saved as fps 0, is uncapped) and above-normal process priority.
//
// The launcher contract (Lodoss's, port/README.md) is handled here, before the kit starts:
//   --version                       prints the build's identity and exits
//   --data-directory DIR            the data folder (settings, saves, logs, dumps) instead of data\ beside the exe
//   --assets DIR                    the disc image is the .cue or .gdi in DIR (what --setup-only copied), or the image.bin
//                                   a kit's own setup made (console_install), passed on as --disc
//   --setup-only, --verify-assets   runtime/install.c, without a window or sound
//   --no-dialog                     no message box, even for a crash
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <io.h>
#include <string>
#include <vector>
#include <windows.h>
#include "host.h"
#include "rate_options.h"
#include "region_guard.h"
#include "host_internal.hpp"
#include "path_utf8.h"

// Hybrid laptops (an Intel or AMD integrated GPU beside an NVIDIA or AMD one): these two exports from the exe ask the
// drivers to run the program on the discrete GPU. They live here, in the object that holds main(), so every Core-built
// game has them: the linker always takes this object, also when the Core is a static library (Deathrow's CMake), where
// a file of its own could be dropped. A game must not define them as well (a duplicate symbol). The log's
// "gfx: drawing on <card>" (present_device.c) says which GPU a run got. tests/test_native_game.py reads the exe's exports.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace {

const char *option(int argc, char **argv, const char *name) // the last value of an option, or nullptr
{
    const char *found = nullptr;
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], name)) found = argv[i + 1];
    return found;
}

bool has_flag(int argc, char **argv, const char *name)
{
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], name)) return true;
    return false;
}

bool setup_requested(int argc, char **argv)
{
#ifdef PORT_SETUP_OWNS_WORK
    if (has_flag(argc, argv, "--setup")) return true;
#endif
    return has_flag(argc, argv, "--setup-only");
}

// --setup-only or --verify-assets: the exit code from runtime/install.c.
int install(int argc, char **argv, const char *data)
{
    bool setup = setup_requested(argc, argv);
    const char *disc = option(argc, argv, "--disc"), *assets = option(argc, argv, "--assets");
    if (setup && !data) {
        std::fprintf(stderr, "error: --setup-only needs --data-directory\n");
        return 1;
    }
    host_set_args(argc, argv);
#ifndef PORT_SETUP_OWNS_WORK
    if (data) {
        host::prepare_data_dir();
        port_log_open((host::logs_dir() / "setup.log").string().c_str());
    }
#endif
    port_log("%s\n", port_console.version);
    if (setup) {
        if (!disc) {
            std::fprintf(stderr, "error: --setup-only needs --disc\n");
            return 4;
        }
#ifdef PORT_SETUP_OWNS_WORK
        return port_setup(disc, data); // validate before creating any directories or logs
#else
        return port_setup(disc, std::filesystem::absolute(data).string().c_str());
#endif
    }
    if (!assets) {
        std::fprintf(stderr, "error: --verify-assets needs --assets\n");
        return 4;
    }
    return port_verify_assets(assets);
}

} // namespace

static bool headless, no_window;
extern "C" int host_headless(void) { return headless; }
extern "C" int host_audio_silent(void) { return headless || no_window; }

#ifdef PORT_SETUP_OWNS_WORK
extern "C" int port_content_paths(const char *assets, const char *data);
#endif

int main(int, char **)
{
    // Batch console writes during shader creation. The file log still flushes per line.
    if (_isatty(_fileno(stdout))) std::setvbuf(stdout, nullptr, _IOFBF, 65536);
    // Paths are UTF-8 (port/CONTRACT.md "Paths"): the command line is taken wide and handed on as UTF-8, and the C
    // library's narrow opens read UTF-8, so a disc or folder outside the ANSI code page (a Japanese disc name on an
    // English Windows) opens. LC_CTYPE only: numbers print and parse as before. Before anything opens a file.
    const bool utf8_crt = std::setlocale(LC_CTYPE, ".UTF8") != nullptr;
    int argc = 0;
    char **argv = port_utf8_argv(&argc);
    headless = has_flag(argc, argv, "--headless");
    no_window = has_flag(argc, argv, "--no-window");
    if (!utf8_crt)
        port_log_early("paths: this C library has no UTF-8 locale; a path outside the ANSI code page may not open\n");
#if defined(__SANITIZE_ADDRESS__)
    // An AddressSanitizer build's planted error (tools/build.py --asan, DP_ASAN_PLANT=1): one byte written past a heap block,
    // so a checked run proves that the build reports one before its silence is taken as clean.
#pragma warning(suppress : 4996)
    if (const char *plant = std::getenv("DP_ASAN_PLANT"); plant && plant[0] == '1') {
        volatile char *block = static_cast<volatile char *>(std::malloc(8));
        block[8] = 1;
        std::free(const_cast<char *>(block));
    }
#endif
    const char *fixed = option(argc, argv, "--fixed-clock"), *settings = option(argc, argv, "--settings");
    const char *data = option(argc, argv, "--data-directory"), *assets = option(argc, argv, "--assets");
    if (has_flag(argc, argv, "--version")) {
        std::printf("%s\n", port_console.version);
        return 0;
    }
    bool installing = setup_requested(argc, argv) || has_flag(argc, argv, "--verify-assets");
#ifdef PORT_SETUP_OWNS_WORK
    // A sealed installer must validate the destination before host logs or saves can touch it.
    if (installing) return install(argc, argv, data);
    if (!has_flag(argc, argv, "--stopped-screen") &&
        !port_content_paths(assets, data ? data : host_data_folder())) return 2;
#endif
    if (has_flag(argc, argv, "--stopped-screen")) return host::stopped_screen_main(); // host_stopped.cpp started it
    bool scripted = (fixed && std::strcmp(fixed, "0") != 0) || headless || installing;
    // --no-window is a play run (settings, defaults, game log, log rotation) that opens nothing: not scripted
    std::vector<std::string> args{argc > 0 ? argv[0] : "port.exe"};
    host::resume_wait(); // Help > Resume before the last crash started this run: the one that did ends first
    if (data) host::set_data_dir(data);
    host::crash_install(!scripted && !has_flag(argc, argv, "--no-dialog") && !has_flag(argc, argv, "--no-window"));
    if (installing) return install(argc, argv, data);
    if (!scripted || data) {
        host::prepare_data_dir();
        if (!scripted) host::rotate_logs();
        args.insert(args.end(), {"--log", (host::logs_dir() / "port.log").string()});
    }
    if (!scripted) args.insert(args.end(), {"--seconds", "0"}); // a play run has no watchdog, whatever its launcher passes
    if (data) args.insert(args.end(), {"--save-dir", (host::data_dir() / "saves").string(), "--dump-dir",
                                       (host::data_dir() / "dumps").string()});
    if (!scripted) {
        // A play run gets above-normal priority. At normal priority a background job using every core (a compiler,
        // measured on build box A) held the game's thread for up to 600 ms at a time: the sound ran dry and the picture
        // stalled. Scripted runs stay at normal priority, so a test never crowds the machine's other work.
        SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
        // Nor is it power throttled. Windows 11 may move a process with no visible window, whose game thread sleeps
        // between polls, onto slow cores and coarse timers (EcoQoS): on a hybrid laptop the movie wait's naps then
        // stretched one blank in twelve to 33-55 ms. --power-throttle leaves it to Windows, for comparing.
        if (!has_flag(argc, argv, "--power-throttle")) {
            PROCESS_POWER_THROTTLING_STATE pt{};
            pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
            pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4u; // 0x4: ..._IGNORE_TIMER_RESOLUTION
            pt.StateMask = 0;                                                  // 0: throttle neither
            SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt);
        }
        args.insert(args.end(), {"--present", "auto", "--fps", "144", "--game-log", "on"});
        if (!settings || std::strcmp(settings, "none") != 0) {
            std::filesystem::path file = settings ? std::filesystem::path(settings) : host::data_dir() / "settings.txt";
            if (settings && host::settings_is_json(file)) {
                port_log_early("settings: %s is an older build's JSON; left as it is (read once to carry over), this build's "
                               "settings are %s\n", file.string().c_str(), (host::data_dir() / "settings.txt").string().c_str());
                host::settings_legacy(file);
                file = host::data_dir() / "settings.txt";
            }
            std::vector<std::string> saved = host::settings_args(file);
            args.insert(args.end(), saved.begin(), saved.end());
            host::settings_use(file); // the menu's choices go back into it
        }
    }
    if (assets) {
        char image[1024];
        if (!port_find_image(assets, image, sizeof image)) {
            port_media_fail(4, "No readable game image in %s.", assets);
            host_stopped(port_startup_error(), 4, HOST_STOPPED_AUTO);
            return 4;
        }
        args.insert(args.end(), {"--disc", image});
    }
    for (int i = 1; i < argc; i++) args.emplace_back(argv[i]);
    const unsigned *sim = port_console.sim_rates ? port_console.sim_rates() : nullptr;
    if (const char *bad = host::rate_options(args, port_rates, sim)) {
        static const unsigned shared[] = {30, 50, 60, 120, 144, 0};
        std::fprintf(stderr, "error: %s requires %s\n", bad,
                     !std::strcmp(bad, "--present") ? "tick, auto or off" :
                     host::rate_list(sim && !std::strcmp(bad, "--sim-hz") ? sim : shared).c_str());
        return 1;
    }
    std::vector<char *> list;
    for (std::string &a : args) list.push_back(a.data());
    list.push_back(nullptr);
    int code = port_main(static_cast<int>(args.size()), list.data());
    // A start-up the kit gave up on (no disc, no device, no boot file): its log says why; the window says so too.
    if (code) {
        const char *why = port_startup_error();
        host_stopped(why ? why : "the start-up stopped before the game ran (the log above says why)", code, HOST_STOPPED_AUTO);
    }
    return code;
}
