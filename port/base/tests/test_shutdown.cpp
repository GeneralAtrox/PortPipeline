// In an MSVC scratch directory with BASE set to port/base:
// cl /nologo /W4 /WX /std:c11 /c /I"%BASE%" "%BASE%/rewind.c" "%BASE%/frame_diag.c" "%BASE%/game_log_end.c"
// cl /nologo /W4 /WX /std:c++20 /EHsc /DNOMINMAX /I"%BASE%" "%BASE%/tests/test_shutdown.cpp" rewind.obj frame_diag.obj game_log_end.obj
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <process.h>
#include "host.h"
#include "rewind.h"
#include "game_log.h"
extern "C" {
#include "game_log_priv.h"
#include "scene_dump.h"
#include "session.h"
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::_Exit(1); } } while (0)
#include "rewind_fixture.hpp"

// No game logging, no renderer, no actual save files. The real port_exit
// common path must still drain gameplay and visual history.
extern "C" {
const PortConsole port_console{"test", "test", "test", "1", 320, 240, hz, 0, 0, nullptr};
int session_replaying() { return 0; }
void port_log(const char *, ...) {}
void port_setting_set(const char *, const char *) {}
int gl_on, gl_started;
u32 gl_every, gl_save, gl_poll_frame, gl_poll_vblank, gl_saved_at, gl_fault_at;
ULONGLONG gl_t0;
char gl_note[600], gl_note_rec[PATH_CAP];
GameLogCost gl_cost;
void end_line(const char *, ...) { CHECK(false); }
void log_dir(char *, size_t) {}
int autosave_path(char *, size_t) { return 0; }
void recording_header(char *, size_t) {}
const u32 scene_field_count = 0;
char *const *host_args(int *argc) { *argc = 0; return nullptr; }
void host_stopped(const char *, int, int) { CHECK(false); }
void game_log_line(const char *, ...) {}
void port_log_flush() {}
const char *port_log_path() { return ""; }
int port_delete_file(const char *) { CHECK(false); return 0; }
void *port_find_first_file(const char *, WIN32_FIND_DATAA *) { return INVALID_HANDLE_VALUE; }
int port_find_next_file(void *, WIN32_FIND_DATAA *) { return 0; }
void scene_stamp(char *, u32) {}
void scene_dump_shutdown(int) {}
int scene_make_dir(const char *) { CHECK(false); return 0; }
const char *scene_full_path(const char *, char *, u32) { return ""; }
char *scene_replay_command(const char *, const char *, u32, u32) { return nullptr; }
u32 session_reads() { return 0; }
int session_write(const char *, const char *) { CHECK(false); return 0; }
}

static void verify()
{
    CHECK(!live && !frame_history_bytes() && !frame_history_count() && gpu_releases);
    CHECK(!frame_history(0, nullptr) && !rewind_checkpoint(now) && !save_state_pending);
}

int main(int argc, char **argv)
{
    namespace fs = std::filesystem;
    if (argc == 1) {
        auto exe = fs::absolute(argv[0]), cwd = fs::current_path();
        auto root = cwd / ("cache-test-" + std::to_string(_getpid()));
        CHECK(fs::create_directory(root));
        fs::current_path(root);
        for (auto mode : {L"close", L"return"}) {
            CHECK(_wspawnl(_P_WAIT, exe.c_str(), L"test_shutdown", mode, nullptr) == 0);
            CHECK(fs::is_empty(root));
        }
        fs::current_path(cwd);
        CHECK(fs::remove(root));
        std::puts("PASS: port_exit and CRT cleanup, zero gameplay tokens, thumbnails, GPU history or temp files");
        return 0;
    }
    CHECK(SetEnvironmentVariableW(L"TEMP", fs::current_path().c_str()));
    CHECK(SetEnvironmentVariableW(L"TMP", fs::current_path().c_str()));
    CHECK(!std::atexit(verify)); // runs after the host's cleanup
    game_log_start();
    CHECK(rewind_option("--rewind-60s", "on") == 2);
    for (now = hz; now <= 10 * hz; now += hz) {
        rewind_safe_point(0);
        CHECK(rewind_checkpoint(now) == now);
        frame_diag_cpu(&now, 1, 1, 1);
        frame_diag_poll(now);
    }
    CHECK(live == 10 && frame_history_count() == 10 && frame_history_bytes() >= 16 * THUMB_PIXELS * sizeof(u32) && frame_history_bytes() <= 160 * mib);
    CHECK(frame_history(0, nullptr)->vb == 10 * hz && rewind_checkpoint(now) == 10 * hz);
    rewind_safe_point(0); // shutdown must also drain a just-submitted snapshot
    save_state_pending = SAVE_STATE_SAVE << 8 | REWIND_SLOT;
    if (std::string_view(argv[1]) == "close") {
        game_log_end("the window was closed", 0, 0);
        verify();
        rewind_shutdown(); // repeated shutdown and the later atexit are harmless
        verify();
    }
    return 0;
}
