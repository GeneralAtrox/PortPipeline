// Exercise the real speed tables and defer menu picks until a simulated pad read.
#pragma once
static std::vector<std::pair<int, int>> pending;
static unsigned posts, launched;
static bool hero_running, refuse_start;

static int hero_start()
{
    CHECK(!hero_running);
    hero_running = !refuse_start;
    return hero_running;
}
static void hero_stop() { CHECK(hero_running); hero_running = false; }
static int hero_available() { return hero_running && port_addon_enabled("hero_msaa"); }

static void drain()
{
    for (auto [tag, value] : pending) CHECK(port_addons_pick(tag, value));
    pending.clear();
}

extern "C" {
void port_menu_post(int tag, int value) { ++posts; pending.emplace_back(tag, value); }
void game_log_line(const char *, ...) {}
int session_note_replayed(const char *, void *, u32) { return 0; }
void session_save_read(const char *, const void *, u32, int) {}
u32 session_reads() { return 0; }
u64 host_ticks(u32) { return 0; }
const PortMenuItem *game_menu_extra(unsigned *n)
{
    static const PortMenuItem game[] = {
        {"Game", "&Playable Humans", PORT_MENU_COMMAND, nullptr, nullptr, [](int) {
             CHECK(hero_available() && !model.dirty);
             auto saved = host::settings_args(host::g_file);
             auto it = std::find(saved.begin(), saved.end(), "--addon.hero_msaa");
             CHECK(it != saved.end() && it + 1 != saved.end() && it[1] == "on");
             ++launched;
         }, nullptr, nullptr, 0, hero_available},
        {"Game", "Character and &weapon selector", PORT_MENU_COMMAND, nullptr, nullptr, [](int) { launched += 2; }},
        {"Display", "Scale", PORT_MENU_SUBMENU, "internal-res"},
        {"Display", "Samples", PORT_MENU_SUBMENU, "msaa"},
        {"Game", "Music && &sound", PORT_MENU_CHECK, nullptr, [] { return 0; }}
    };
    *n = static_cast<unsigned>(std::size(game));
    return game;
}
}

namespace host {
const PortMenuItem *menu_extras(unsigned *n)
{
    static const auto items = [] {
        unsigned count;
        auto game = game_menu_extra(&count);
        std::vector<PortMenuItem> list(game, game + count);
        auto options = port_options_menu(&count);
        list.insert(list.end(), options, options + count);
        return list;
    }();
    *n = static_cast<unsigned>(items.size());
    return items.data();
}
void menu_extra_apply(unsigned i, unsigned choice)
{
    unsigned n;
    const auto *items = menu_extras(&n);
    CHECK(i < n && (!items[i].available || items[i].available()));
    items[i].set(static_cast<int>(choice));
}
unsigned menu_entries(const PortMenuItem &, std::vector<std::string> *) { return 0; }
}

static void check_menu()
{
    CHECK(panel_disabled && !hero_running);
    CHECK(shown("Game speed (100% is normal)") && shown("100% (normal)"));
    CHECK(shown("Fast forward speed") && shown("As fast as it goes") && shown("Fast forward: toggle"));
    CHECK(shown("Music & sound") && shown(heading));
    for (size_t i = 0; (i = screen.find('&', i)) != screen.npos; ++i)
        CHECK(i && screen[i - 1] == ' ' && screen[i + 1] == ' ');
    click("##value"); // last combo, fast forward
    frame(1100);
    CHECK(widgets.contains("2x") && widgets.contains("3x") && widgets.contains("As fast as it goes"));
    click("As fast as it goes");
    frame(1100);
    click("Playable Humans");
    CHECK(!launched);
    refuse_start = true;
    click("Hero");
    CHECK(!model.addons[0].checked && panel_disabled && !hero_running);
    refuse_start = false;
    click("Hero");
    CHECK(model.dirty && model.addons[0].checked && model.msaa == "1x");
    CHECK(hero_available() && !panel_disabled && !posts);
    click("Hero");
    CHECK(!hero_running && panel_disabled);
    click("Hero");
    CHECK(hero_available() && !panel_disabled);
}

static void check_live_solo()
{
    auto before = host::settings_args(host::g_file);
    frame(1100);
    click("Hero");
    click("Solo###solo");
    CHECK(audio_stem_preview() >= 0);
    customiser::resume();
    CHECK(pending.size() == 1 && model.dirty && hero_running);
    drain();
    CHECK(host::settings_args(host::g_file) == before);
    click("Reset to Default");
    CHECK(!hero_running);
    click("Done", false);
    CHECK(pending.size() == 1 && audio_stem_preview() == -1);
    drain();
    customiser::open();
}
