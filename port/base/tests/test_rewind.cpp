// From a scratch directory in an MSVC developer shell (BASE points at port/base):
// cl /nologo /W4 /WX /std:c11 /c /I"%BASE%" "%BASE%/rewind.c" "%BASE%/frame_diag.c"
// cl /nologo /W4 /WX /std:c++20 /EHsc /DNOMINMAX /I"%BASE%" "%BASE%/host_settings.cpp" "%BASE%/tests/test_rewind.cpp" rewind.obj frame_diag.obj
// .\test_rewind.exe
#include <cstdio>
#include <cstdlib>
#include <process.h>
#include "host_internal.hpp"
#include "host.h"
#include "rewind.h"
#include "rewind_limits.h"
#include "save_state.h"
#include "frame_diag.h"
extern "C" {
#include "session.h"
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

#include "rewind_fixture.hpp"
extern "C" {
const PortConsole port_console{"test", "test", "test", "1", 320, 240, hz, 0, 0, nullptr};
int session_replaying() { return 0; }
void port_log(const char *, ...) {}
void port_log_early(const char *, ...) { CHECK(false); }
const PortMenuItem *console_menu_extra(unsigned *n) { *n = 0; return nullptr; }
}

static void tick(u32 vb)
{
    now = vb;
    rewind_tick(now);
    long r = InterlockedExchange(&save_state_pending, 0);
    if (r) {
        CHECK((r & 255) == REWIND_SLOT);
        rewind_safe_point((r >> 8) == SAVE_STATE_LOAD);
        rewind_checkpoint(now); // drain before advancing synthetic time by another second
    }
}

static void check_budget()
{
    CHECK(rewind_budget() == 1024 * mib);
    for (auto s : {"63", "1025", "99999999999999999", "384x", "-4294967232", "off"}) {
        CHECK(SetEnvironmentVariableA("DP_REWIND_MB", s));
        CHECK(!rewind_override_mb() && rewind_budget() == 1024 * mib);
    }
    for (auto s : {"64", "384", "385", "768", "1023", "1024"}) {
        CHECK(SetEnvironmentVariableA("DP_REWIND_MB", s));
        auto mb = std::strtoul(s, nullptr, 10);
        CHECK(rewind_override_mb() == mb && rewind_budget() == mb * mib);
    }
    CHECK(SetEnvironmentVariableA("DP_REWIND_MB", nullptr));
}

static void check_window()
{
    // An uninterrupted run retains odd seconds when the first save was at 1 s.
    // Check every possible scrub position for two full phases of the rolling tiers.
    for (u32 t = 1; t <= 123 * hz; ++t) {
        tick(t);
        if (t < 121 * hz) continue;
        CHECK(live == 39);
        const u32 recent = t / hz - 15;
        for (u32 vb = t - 60 * hz; vb <= t; ++vb) {
            u32 second = vb / hz;
            if (second < recent && second % 2 == 0) --second;
            CHECK(rewind_checkpoint(vb) == second * hz);
        }
    }
    CHECK(captures == 123);
    CHECK(!rewind_checkpoint(63 * hz - 1));
    u32 pixel = 0;
    frame_diag_cpu(&pixel, 1, 1, 1);
    frame_diag_poll(now);
    CHECK(frame_history_count() == 1);
    rewind_resume(82 * hz + 37);
    tick(now + 1);
    CHECK(restored == 81 * hz && !frame_history_count());
    CHECK(rewind_checkpoint(123 * hz) == restored);
    tick(82 * hz);
    CHECK(rewind_checkpoint(82 * hz) == 82 * hz);
}

static void check_pressure()
{
    CHECK(SetEnvironmentVariableA("DP_REWIND_MB", "64"));
    payload = 16 * mib;
    for (u32 i = 1; i <= 10; ++i) tick(i * hz);
    CHECK(live == 4 && rewind_checkpoint(hz) == hz);
    CHECK(rewind_checkpoint(7 * hz) <= 7 * hz);
    CHECK(rewind_usage().ram == 64 * mib);
    payload = 65 * mib;
    tick(11 * hz);
    CHECK(live == 4 && rewind_checkpoint(11 * hz) == 10 * hz);
    rewind_reset();
    CHECK(!live);
}

static void check_delayed_save()
{
    tick(hz);
    rewind_tick(2 * hz);
    CHECK(save_state_pending != 0);
    tick(2 * hz + 17);
    for (u32 i = 3; i <= 30; ++i) tick(i * hz);
    // Delaying one capture must never create a gap over two seconds.
    for (u32 vb = hz; vb <= now; ++vb) {
        u32 found = rewind_checkpoint(vb);
        CHECK(found && found <= vb && vb - found < 2 * hz);
    }
    rewind_resume(20 * hz);
    rewind_tick(now + 1);
    CHECK(save_state_pending == ((SAVE_STATE_LOAD << 8) | REWIND_SLOT));
    rewind_set_enabled(0);
    rewind_set_enabled(1);
    CHECK(!rewind_checkpoint(now));
    tick(now + 2);
    CHECK(!live && !rewind_checkpoint(now) && !resets);
    save_state_pending = SAVE_STATE_SAVE << 8;
    rewind_set_enabled(0);
    rewind_tick(now);
    CHECK(save_state_pending == (SAVE_STATE_SAVE << 8));
    save_state_pending = 0;
    rewind_set_enabled(1);
}

static void check_provider()
{
    const ConsoleRewindOps provider{
        nullptr,
        [](u32 vb) -> void * { ++live; return new SaveStateIn{vb}; },
        [](void *p) { return save_state_apply(static_cast<SaveStateIn *>(p)); },
        [](void *p) { save_state_free(static_cast<SaveStateIn *>(p)); },
        nullptr, nullptr, nullptr, nullptr, nullptr
    };
    console_rewind_ops = &provider;
    rewind_reset();
    for (u32 i = 1; i <= 90; ++i) tick(i * hz);
    CHECK(live == 39 && rewind_checkpoint(30 * hz) == 29 * hz);
    rewind_resume(49 * hz + 1);
    tick(now + 1);
    CHECK(restored == 49 * hz);
    rewind_set_enabled(0);
    tick(50 * hz);
    CHECK(!live);
    rewind_set_enabled(1);
    tick(51 * hz);
    CHECK(live == 1);
    rewind_shutdown();
    rewind_shutdown();
    CHECK(!live && !rewind_checkpoint(now));
    console_rewind_ops = nullptr;
    rewind_reset();
    rewind_set_enabled(1);
}

static void check_visual_history()
{
    static u32 origin;
    ConsoleRewindOps ops{};
    ops.clock_ms = []() -> u64 { return (u64)(now - origin) * 1000 / hz; };
    console_rewind_ops = &ops;
    rewind_reset();
    u32 pixels[8] = {0x112233};
    for (u32 i = 0; i <= 600; ++i) {
        now = i * (hz / 10);
        if (i == 300) origin = now; // device clock restarts with the new mode
        if (i == 300 || i == 595) rewind_reset(); // checkpoint barrier
        if (i == 595) frame_diag_gpu(), frame_diag_cpu(nullptr, 0, 0, 0);
        if (i < 300) frame_diag_cpu(pixels, 1, 1, 1);
        else frame_diag_cpu(pixels, 4, 2, i < 595 ? 3 : 4);
        frame_diag_poll(i);
    }
    CHECK(frame_history_count() == 601);
    const u32 *rgba;
    const auto *first = frame_history(600, &rgba);
    CHECK(first->w == 1 && first->h == 1 && rgba[THUMB_PIXELS-1] == 0xff332211);
    CHECK(frame_history(300, &rgba)->sw == 3 && rgba[THUMB_PIXELS-1] == 0xff000000);
    CHECK(frame_history(0, nullptr)->sw == 4 && frame_history(0, nullptr)->time_ms - first->time_ms == 60000);
    frame_diag_json(nullptr, -1, nullptr);
    CHECK(have_diffs);
    frame_diag_json(nullptr, 0, nullptr);
    CHECK(have_diffs);

    // A delayed GPU result keeps the submitting mode even when the next
    // submission and a checkpoint barrier arrive before its readback.
    frame_diag_gpu();
    now += hz / 10;
    g_gfx.frame_w = 800;
    g_gfx.frame_h = 600;
    frame_diag_poll(601);
    rewind_reset();
    now += hz / 10;
    g_gfx.frame_w = 1280;
    frame_diag_poll(602);
    CHECK(frame_history(0, &rgba)->w == 800 && rgba[0] == 0xff123456);
    CHECK(frame_history(1, nullptr)->frame == 600 && frame_history_count() == 601);
    frame_diag_truncate(600 * (hz / 10));
    CHECK(frame_history(0, nullptr)->frame == 600);
    origin = now = 0;
    frame_diag_cpu(pixels, 2, 2, 2);
    frame_diag_poll(603);
    CHECK(frame_history_count() == 601 && !frame_history(0, nullptr)->visual_only);
    CHECK(frame_history(1, nullptr)->frame == 600 && frame_history(1, nullptr)->visual_only);
    frame_diag_reset();
    rewind_set_seconds(300);
    for (u32 i = 0; i <= 3000; ++i) {
        now = i * (hz / 10);
        frame_diag_cpu(pixels, 1, 1, 1);
        frame_diag_poll(i);
    }
    CHECK(frame_history_count() == 3001);
    CHECK(frame_history(0, nullptr)->time_ms - frame_history(3000, nullptr)->time_ms == 300000);
    frame_diag_reset();
    CHECK(!frame_history_count());
    console_rewind_ops = nullptr;
    rewind_shutdown();
}

int main(int argc, char **argv)
{
    // Run preferences through the actual settings reader in fresh processes.
    if (argc == 3) {
        bool on = std::string(argv[1]) != "0";
        SetEnvironmentVariableA("DP_REWIND_MB", on ? "63" : "512");
        CHECK(rewind_seconds() == 60); // the default; the saved preference below replaces it
        auto args = host::settings_args(argv[2]);
        CHECK(args.size() == 2 && args[0] == "--rewind-seconds" && args[1] == argv[1]);
        CHECK(rewind_option(args[0].c_str(), args[1].c_str()) == 2);
        CHECK(rewind_seconds() == std::strtoul(argv[1], nullptr, 10));
        return 0;
    }
    SetEnvironmentVariableA("DP_REWIND_MB", nullptr);
    std::string file = "rewind-settings-" + std::to_string(GetCurrentProcessId()) + ".txt";
    CHECK(!std::filesystem::exists(file));
    host::settings_use(file);
    CHECK(host::settings_args(file).empty() && rewind_seconds() == 60);
    CHECK(rewind_option("--rewind-seconds", "0") == 2 && !rewind_enabled());
    CHECK(rewind_available(0) && !rewind_available(1));
    for (u32 t = 1; t <= 90 * hz; ++t) tick(t);
    CHECK(!captures && !live && !rewind_checkpoint(now));
    check_budget();
    for (auto value : {"off", "on"}) {
        host::settings_set("rewind-60s", value);
        auto args = host::settings_args(file);
        CHECK(args.size() == 2 && args[0] == "--rewind-60s");
        CHECK(rewind_option(args[0].c_str(), args[1].c_str()) == 2);
        CHECK(rewind_seconds() == (std::string(value) == "on" ? 60u : 0u));
    }
    for (auto seconds : {15u, 30u, 120u, 300u, 60u}) {
        rewind_set_seconds(seconds);
        CHECK(rewind_available(1));
        CHECK(_spawnl(_P_WAIT, argv[0], argv[0], std::to_string(seconds).c_str(), file.c_str(), nullptr) == 0);
    }
    CHECK(rewind_option("--rewind-seconds", "61") == 2 && rewind_seconds() == 60);
    check_window();
    resets = 0;
    rewind_tick(83 * hz);
    CHECK(save_state_pending != 0);
    rewind_set_enabled(0);
    CHECK(!rewind_checkpoint(now));
    rewind_tick(83 * hz + 1);
    CHECK(!save_state_pending && !live && !resets && rewind_available(0));
    CHECK(_spawnl(_P_WAIT, argv[0], argv[0], "0", file.c_str(), nullptr) == 0);
    host::settings_use({});
    CHECK(std::filesystem::remove(file));
    CHECK(rewind_option("--rewind-60s", "on") == 2);
    resets = 0;
    check_delayed_save();
    check_provider();
    for (u32 seconds : {15u, 30u, 120u, 300u}) {
        rewind_reset();
        rewind_set_seconds(seconds);
        for (u32 i = 1; i <= seconds + 11; ++i) tick(i * hz);
        CHECK(rewind_checkpoint(11 * hz) == 11 * hz);
        CHECK(rewind_usage().points == rewind_points(seconds));
        rewind_resume(11 * hz);
        tick(now + 1);
        CHECK(restored == 11 * hz);
    }
    rewind_reset();
    rewind_set_seconds(60);
    check_pressure();
    check_visual_history();
    std::puts("PASS: settings, budget, tiered 60s, restore, delayed saves, providers, mode changes and dump history");
}
