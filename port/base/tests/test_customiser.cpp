// From a scratch directory in an MSVC developer shell, set BASE to port/base.
// set IMGUI=%BASE%/third_party/imgui
// cl /nologo /W4 /WX /Gy /std:c11 /c /I"%BASE%" "%BASE%/port_addon.c" "%BASE%/speed.c" "%BASE%/game_options.c"
// set CXX=cl /nologo /W4 /WX /std:c++20 /EHsc /Gy /DNOMINMAX /DIMGUI_ENABLE_TEST_ENGINE /I"%SDL_INCLUDE%" /utf-8 /I"%BASE%"
// cl /nologo /W4 /WX /Gy /std:c11 /c /I"%BASE%" "%BASE%/rewind.c" "%BASE%/frame_diag.c" "%BASE%/audio_stems.c"
// %CXX% /c "%BASE%/controls_ui.cpp" "%BASE%/customiser.cpp" "%BASE%/customiser_ui.cpp" "%BASE%/customiser_presets.cpp" "%BASE%/host_settings.cpp"
// %CXX% /c "%IMGUI%/imgui.cpp" "%IMGUI%/imgui_draw.cpp" "%IMGUI%/imgui_widgets.cpp" "%IMGUI%/imgui_tables.cpp"
// %CXX% "%BASE%/tests/test_customiser.cpp" customiser*.obj imgui*.obj host_settings.obj port_addon.obj controls_ui.obj rewind.obj frame_diag.obj audio_stems.obj speed.obj game_options.obj user32.lib /link /opt:ref
// .\test_customiser.exe
#include <cstdio>
#include <cstdlib>
#include <process.h>
#include "audio_stems.h"
#include "controls.hpp"
#include "customiser.hpp"
#include "host.h"
#include "host_internal.hpp"
#include "port_addon.h"
#include "present.h"
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_internal.h"
#include "rewind.h"
#include "level_edit.h"
#include "autoload.h"
extern "C" {
#include "session.h"
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

namespace fs = std::filesystem;
using customiser::model;
#include "rewind_fixture.hpp"
static fs::path root;
static std::string screen;
using host::SettingsTab;
static SettingsTab page = SettingsTab::Game;
static float height = 800;
static std::map<std::string, ImVec2> widgets;
static bool panel_disabled;
static bool full;
static unsigned fps;
static int vsync;
void ImGuiTestEngineHook_ItemInfo(ImGuiContext *ctx, ImGuiID, const char *label, ImGuiItemStatusFlags)
{
    if (label) widgets[label] = ctx->LastItemData.Rect.GetCenter();
    if (label && std::string_view(label) == "Playable Humans")
        panel_disabled = (ctx->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0;
}
void ImGuiTestEngineHook_ItemAdd(ImGuiContext *ctx, ImGuiID id, const ImRect &box, const ImGuiLastItemData *)
{
    for (auto key : {"##cap", "##present", "##mode", "Gameplay Rewind", "##value"})
        if (id && ctx->CurrentWindow && ctx->CurrentWindow->IDStack.Size && id == ctx->CurrentWindow->GetID(key)) widgets[key] = box.GetCenter();
}
void ImGuiTestEngineHook_Log(ImGuiContext *, const char *, ...) {}
const char *ImGuiTestEngine_FindItemDebugLabel(ImGuiContext *, ImGuiID) { return nullptr; }
constexpr char heading[] = "Gameplay & character mods (separate save)";

extern "C" {
const PortConsole port_console{"test", "test", "test", "1", 320, 240, 60, PORT_CONSOLE_FPSCAP | PORT_CONSOLE_SPEED, 0, nullptr};
const PortMenuItem *console_menu_extra(unsigned *n) { *n = 0; return nullptr; }
int audio_volume() { return 75; }
void audio_set_volume(int, int) {}
int autoload_available() { return 0; }
int autoload_get() { return 0; }
void autoload_set(int) {}
const LevelEdProvider *level_edit_provider() { return nullptr; }
void level_edit_request() { CHECK(false); }
void *host_window_hwnd() { return nullptr; }
unsigned extra_fps() { return fps; }
void extra_set_fps(unsigned n) { fps = n; }
int gfx_vsync() { return vsync; }
void gfx_set_vsync(int on) { vsync = on; }
int input_rumble() { return 0; }
void input_set_rumble(int) {}
int pad_art_on() { return 0; }
void pad_art_set(int) {}
int port_twin_available() { return 0; }
int port_twin_get() { return 0; }
void port_twin_set(int) {}
unsigned input_source_count() { return 0; }
const char *input_source_name(unsigned) { return ""; }
u32 input_bind_get(unsigned) { return 0; }
const char *input_bind_text(unsigned, char *, size_t) { return ""; }
void input_bind_toggle(unsigned, unsigned) {}
int input_kbm_steer_get(int) { return 0; }
void input_kbm_steer_set(int, int) {}
const char *gfx_aspect_text() { return "4:3"; }
int gfx_set_aspect(const char *) { return 1; }
int input_scripted() { return 0; }
int session_replaying() { return 0; }
int session_marked(const char *) { return 0; }
void session_mark(const char *) {}
NpSession *np_current() { return nullptr; }
void port_log(const char *, ...) {}
void port_log_early(const char *, ...) { CHECK(false); }
}

namespace host {
fs::path data_dir() { return root; }
const char *online_locked() { return nullptr; }
int resolution_index() { return 0; }
const char *resolution_label(unsigned) { return nullptr; }
void resolution_pick(unsigned) { CHECK(false); }
Prefs &prefs() { static Prefs p; return p; }
bool manual_pause() { return false; }
bool window_fullscreen() { return full; }
void window_set_fullscreen(bool on) { full = on; }
bool mouse_keep() { return false; }
void mouse_keep_set(bool) {}
void resume_start(void *) {}
bool resume_find(fs::path *, unsigned *) { return false; }
}

namespace controls {
std::vector<Action> actions() { return {{"Jump", 1, 0}, {"Frame history", 0, ~0u, Scrub}}; }
std::string source_name(int) { return "Mouse"; }
bool uses_mouse(const Action &, int) { return false; }
std::string binding(const Action &, bool) { return {}; }
std::string assign(const Action &, int) { return {}; }
void clear(const Action &) {}
void reset(int) {}
int key_code(const SDL_Event &) { return 0; }
}

static bool shown(const char *s) { return screen.find(s) != screen.npos; }

static void frame(float width, bool open = true)
{
    screen.clear();
    widgets.clear();
    ImGui::GetIO().DisplaySize = {width, height};
    ImGui::NewFrame();
    ImGui::LogToClipboard(); // redirected to screen below
    CHECK(customiser::draw(page) == open);
    ImGui::LogFinish();
    ImGui::Render();
}

static void click(const char *label, bool open = true)
{
    if (!widgets.contains(label)) std::fprintf(stderr, "Missing widget %s\n", label);
    CHECK(widgets.contains(label));
    auto &io = ImGui::GetIO();
    auto pt = widgets.at(label);
    io.AddMousePosEvent(pt.x, pt.y);
    frame(1100);
    io.AddMouseButtonEvent(0, true);
    frame(1100);
    io.AddMouseButtonEvent(0, false);
    frame(1100, open);
}

#include "settings_menu_fixture.hpp"

static void restart(bool on)
{
    drain();
    port_addons_shutdown();
    auto args = host::settings_args(host::g_file);
    unsigned mods = 0;
    for (size_t i = 0; i < args.size(); i += 2) {
        if (!args[i].starts_with("--addon.")) continue;
        CHECK(args[i] != "--addon.lua_mods" && args[i] != "--addon.vm");
        if (args[i] == "--addon.hero_msaa" || args[i] == "--addon.story") {
            CHECK(args[i + 1] == (on ? "on" : "off"));
            ++mods;
        }
        CHECK(port_addons_option(args[i].c_str(), args[i + 1].c_str()) == 2);
    }
    CHECK(mods == 2);
    port_addons_init(1);
    CHECK((port_addon_enabled("hero_msaa") != 0) == on && (port_addon_enabled("story") != 0) == on);
    customiser::open();
    CHECK(!model.locked && model.addons[0].checked == on && model.addons[2].checked == on);
}

static int start() { return 1; }
static int unavailable() { return 0; }

static void check_solo()
{
    audio_stems_begin();
    int hidden = audio_stem_register("debug", "Debug", AUDIO_DEBUG);
    int a = audio_stem_register("a", "Channel 1", AUDIO_ADVANCED);
    int b = audio_stem_register("b", "Channel 2", AUDIO_ADVANCED);
    audio_stem_solo(AUDIO_MUSIC);
    CHECK(audio_stems_active() && !audio_stem_preview_ready());
    CHECK(audio_stem_gain(AUDIO_SFX) == 0 && !audio_stem_preview_ready());
    CHECK(audio_stem_gain(AUDIO_MUSIC) == 1 && audio_stem_preview_ready());
    audio_stem_solo(hidden);
    CHECK(!audio_stems_active());
    for (auto value : {"master=0.75", "master=mute", "music=0.375", "music=mute", "sfx=0.25", "b=mute"})
        CHECK(audio_stems_option("--audio-stem", value) == 2);
    audio_stem_solo(AUDIO_MASTER);
    CHECK(audio_stem_gain(AUDIO_MASTER) == .75f && audio_stem_gain(AUDIO_MUSIC) == 0);
    audio_stem_solo(AUDIO_MUSIC);
    CHECK(audio_stem_gain(AUDIO_MASTER) == .75f && audio_stem_gain(AUDIO_MUSIC) == .375f);
    CHECK(audio_stem_gain(AUDIO_SFX) == 0 && audio_stem_gain(AUDIO_VOICES) == 0);
    CHECK(audio_stem_gain(a) == 1);
    audio_stem_solo(b);
    CHECK(!audio_stem_preview_ready() && audio_stem_gain(a) == 0 && audio_stem_gain(b) == 1);
    CHECK(audio_stem_gain(AUDIO_MASTER) == .75f && audio_stem_gain(AUDIO_SFX) == .25f);
    CHECK(!audio_stems_finish());
    audio_stem_solo(-1);
    CHECK(audio_stem_gain(AUDIO_MASTER) == 0 && audio_stem_gain(AUDIO_MUSIC) == 0);
    CHECK(audio_stem_gain(AUDIO_SFX) == .25f && audio_stem_gain(a) == 1 && audio_stem_gain(b) == 0);
    auto args = host::settings_args(host::g_file);
    auto key = std::find(args.begin(), args.end(), "--audio.stem.b");
    CHECK(key != args.end() && key + 1 != args.end() && key[1] == "mute");
}

int main()
{
    root = fs::current_path() / ("customiser-test-" + std::to_string(_getpid()));
    CHECK(fs::create_directory(root));
    host::settings_use(root / "settings.txt");
    SetEnvironmentVariableA("DP_REWIND_MB", nullptr);
    ImGui::CreateContext()->TestEngineHookItems = true;
    controls::init_ui(.85f);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *s) { screen = s; };
    unsigned char *pixels;
    int w, h;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &w, &h);

    constexpr unsigned separate = PORT_ADDON_SAVE_ISOLATED;
    const PortAddon items[] = {
        {"lua_mods", "Script VM", "", nullptr, 0, separate | PORT_ADDON_MOD_VM, nullptr, start},
        {"vm", "Other VM", "", nullptr, 0, PORT_ADDON_MOD_VM, nullptr, start},
        {"hero_msaa", "&Hero", "Live character.", nullptr, 0, separate | PORT_ADDON_LIVE, nullptr, hero_start, hero_stop},
        {"visual", "Visual", "", nullptr, 0, PORT_ADDON_LIVE, nullptr, start},
        {"story", "Story", "Extra story.", nullptr, 0, separate, nullptr, start},
        {"locked", "Locked", "Missing data.", nullptr, 0, separate, unavailable, start},
    };
    for (auto &item : items) CHECK(port_addon_register(&item));
    port_addons_init(1);
    CHECK(port_options_option("--fast-forward", "max") == 2);
    check_solo();
    customiser::open();
    CHECK(!model.locked && model.addons.size() == 4);
    CHECK(model.addons[0].save_isolated && model.addons[0].live && !model.addons[0].checked);
    CHECK(!model.addons[1].save_isolated && model.addons[1].checked);
    CHECK(model.addons[2].save_isolated && !model.addons[2].live && !model.addons[2].checked);
    CHECK(model.addons[3].save_isolated && !model.addons[3].available);
    CHECK(model.available() == 1 && model.enabled() == 1);
    for (float width : {480.f, 1100.f}) {
        frame(width);
        CHECK(screen.find("Native improvements") < screen.find("Visual"));
        CHECK(screen.find("Visual") < screen.find(heading));
        CHECK(screen.find(heading) < screen.find("Hero") && shown("Hero"));
        CHECK(shown("1 of 1 enabled") && !shown("VM"));
        CHECK(shown("Extra story. Applies after restart.") && !shown("Live character. Applies"));
        CHECK(shown("Unavailable. Missing data."));
    }
    check_menu();
    model.toggle(model.addons[2]);
    CHECK(model.enabled() == 1 && !model.isolated() && !posts);
    frame(1100);
    CHECK(shown("1 of 1 enabled"));
    CHECK(customiser::write_profile(model, "Custom"));
    host::settings_use(root / "missing" / "settings.txt");
    click("Playable Humans");
    CHECK(model.dirty && model.command == -1 && !launched && !posts);
    host::settings_use(root / "settings.txt");
    click("Playable Humans", false);
    CHECK(!launched && !model.dirty && posts == 1);
    customiser::resume();
    CHECK(launched == 1);
    CHECK(port_addon_enabled("hero_msaa") && !port_addon_enabled("story"));
    customiser::open();
    CHECK(model.addons[2].checked); // pending restart
    restart(true);

    model.defaults(false);
    frame(1100);
    CHECK(!hero_running && panel_disabled);
    CHECK(!model.enabled() && !model.addons[0].checked && !model.addons[2].checked);
    CHECK(customiser::load_preset("Custom"));
    frame(1100);
    CHECK(hero_running && !panel_disabled);
    CHECK(model.addons[0].checked && model.addons[2].checked);
    model.defaults(true); // Author's Selection and Reset to Default
    frame(1100);
    CHECK(!hero_running && panel_disabled);
    CHECK(model.enabled() == 1 && !model.addons[0].checked && !model.addons[2].checked);
    model.quality("msaa", "4x");
    CHECK(!model.addons[0].checked && !model.addons[3].checked);
    CHECK(customiser::save() && posts == 2);
    CHECK(!port_addon_enabled("hero_msaa") && port_addon_enabled("story"));
    restart(false);
    check_live_solo();

    std::erase_if(model.addons, [](const auto &a) { return !a.save_isolated; });
    frame(1100);
    CHECK(shown(heading) && !shown("Author's Selection") && !shown("Native improvements"));
    customiser::open();
    std::erase_if(model.addons, [](const auto &a) { return a.save_isolated; });
    frame(480);
    CHECK(!shown(heading) && shown("Native improvements"));
    customiser::open();
    frame(1100);
    CHECK(shown("Settings") && shown("Game") && shown("Rendering") && shown("Inputs"));
    CHECK(shown("Presets") && shown("Save preset...") && shown("Reset to Default") && shown("Done"));
    CHECK(shown("Playable Humans") && shown("Character and weapon selector") && !shown("FPS cap"));
    CHECK(shown("Master") && shown("Music") && shown("SFX") && shown("Voices") && shown("Advanced channels"));
    auto saved = host::settings_args(host::g_file);
    click("Solo###solo"); // last visible basic row
    CHECK(audio_stem_preview() == AUDIO_VOICES && !model.dirty);
    frame(1100);
    click("Stop###solo");
    CHECK(audio_stem_preview() == -1 && audio_stem_gain(AUDIO_MASTER) == 0);
    frame(1100);
    click("Solo###solo");
    click("Done", false);
    CHECK(audio_stem_preview() == -1 && host::settings_args(host::g_file) == saved);
    host::settings_set("audio.stem.sfx", "0.375");
    host::settings_set("audio.stem.b", "mute");
    height = 1600;
    customiser::open();
    frame(1100);
    click("Advanced channels");
    frame(1100);
    CHECK(shown("Channel 2"));
    click("Solo###solo");
    CHECK(audio_stem_preview() == model.stems.back().handle && model.stems.back().muted);
    CHECK(audio_stem_gain(model.stems.back().handle) == 1 && !model.dirty);
    model.quality("aspect", "4:3");
    click("Done", false);
    CHECK(audio_stem_preview() == -1 && audio_stem_gain(model.stems.back().handle) == 0);
    saved = host::settings_args(host::g_file);
    auto sfx = std::find(saved.begin(), saved.end(), "--audio.stem.sfx");
    CHECK(sfx != saved.end() && sfx + 1 != saved.end() && sfx[1] == "0.375");
    height = 800;
    customiser::open();
    frame(1100);
    CHECK(!rewind_enabled() && shown("Gameplay Rewind") && shown("0 MB disk"));
    click("Gameplay Rewind");
    frame(1100);
    click("1 min");
    frame(1100);
    CHECK(rewind_seconds() == 60 && shown("MB RAM") && shown("0 MB disk"));
    auto args = host::settings_args(host::g_file);
    auto flag = std::find(args.begin(), args.end(), "--rewind-seconds");
    CHECK(flag != args.end() && flag + 1 != args.end() && flag[1] == "60");
    click("Rendering");
    frame(1100);
    CHECK(page == SettingsTab::Rendering && !shown("Gameplay Rewind") && !shown("Playable Humans"));
    CHECK(shown("Aspect ratio") && shown("Internal resolution") && shown("Output resolution"));
    CHECK(shown("MSAA") && shown("Frame pacing") && shown("FPS cap") && shown("Present mode / VSync"));
    CHECK(shown("Windowed") && !shown("FPS counter"));
    click("##cap");
    frame(1100);
    click("120 FPS");
    CHECK(fps == 120);
    click("##present");
    frame(1100);
    click("VSync");
    CHECK(vsync == 1);
    click("##mode");
    frame(1100);
    click("Fullscreen");
    CHECK(full);
    CHECK(host::prefs().fps_counter);
    args = host::settings_args(host::g_file);
    CHECK(std::find(args.begin(), args.end(), "--fps-counter") == args.end());
    for (auto key : {"--fps", "--vsync"}) {
        auto it = std::find(args.begin(), args.end(), key);
        CHECK(it != args.end() && it + 1 != args.end() && it[1] == (std::string_view(key) == "--fps" ? "120" : "on"));
    }
    click("Inputs");
    frame(1100);
    CHECK(page == SettingsTab::Inputs && shown("Game Controls") && shown("Keyboard") && shown("Mouse"));
    CHECK(shown("Game actions") && shown("Jump") && shown("Port shortcuts") && !shown("Frame pacing"));
    click("Keyboard");
    CHECK(shown("Assign key"));
    click("Mouse");
    CHECK(shown("Button assignments") && shown("Sensitivity"));
    click("Game");
    frame(1100);
    click("Character and weapon selector", false);
    customiser::resume();
    CHECK(launched == 3);
    ImGui::DestroyContext();
    port_addons_shutdown();
    host::settings_use({});
    fs::remove_all(root);
    std::puts("PASS: Settings tabs, solo, persistence, remapper, commands, rewind, live mods, restart, presets and defaults");
}
