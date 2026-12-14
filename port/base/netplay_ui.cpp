#include <cstdio>
#include "settings_ui.hpp"
#include "controls.hpp"
#include "host_internal.hpp"
#include "netplay_ui.h"
#include "np_discover.h"
#include "port_addon.h"
#include "host.h"

namespace {
using namespace settings_ui;
bool restart_now;
double copied_until;
ImGuiID copied_id;

NpGame game{};
const char *room_title;
NpConfig config{};
NpSession *live;
NpDiscovery *scanner;
int controller, port = 27840, delay = 3, request;
bool open, join, connecting, internet = true;
char reply[96]{};
char direct[128]{}, ip[48]{}, notice[180]{};

void leave()
{
    if (live) {
        np_leave(live, 150);
        np_close(live, 0);
        live = nullptr;
        host_online_match(0, nullptr);
    }
    connecting = false;
}

void address()
{
    if (*ip) return;
    char addr[32]{};
    if (!np_preferred_address(addr, sizeof addr)) std::snprintf(addr, sizeof addr, "127.0.0.1");
    std::snprintf(ip, sizeof ip, "%s:%d", addr, port);
}

void launch(bool guest)
{
    request = guest ? 2 : 1;
    *notice = 0;
    open = false;
}
}

extern "C" void np_live_register(const NpGame *g, const NpConfig *defaults)
{
    leave();
    np_ui_done();
    request = 0;
    *ip = *reply = 0;
    game = g ? *g : NpGame{};
    config = defaults ? *defaults : NpConfig{};
    port = config.port > 0 ? config.port : 27840;
    delay = config.delay >= 0 && config.delay <= 30 ? config.delay : 3;
}

extern "C" int np_live_available() { return game.players >= 2; }

extern "C" int np_live_poll(NpSession **session, int *seat)
{
    *session = nullptr;
    if (seat) *seat = controller;
    if (request == 3) leave();
    if ((request == 1 || request == 2) && !live && np_live_available()) {
        config.port = port;
        config.delay = delay;
        config.advertise = 1;
        config.internet = internet;
        *reply = 0;
        config.wait_first = 0;
        config.join = request == 2 ? direct : nullptr;
        NpGame adapter = game;
        if (!adapter.addon) adapter.addon = port_addons_net_ops();
        live = np_start(&adapter, &config);
        if (!live) std::snprintf(notice, sizeof notice, "Could not open UDP port %d or resolve the host.", port);
        else {
            connecting = request == 2;
            open = true;
            if (!connecting) np_set_setup(live, nullptr, 0);
            host_online_match(!connecting, connecting ? "joining" : "hosting");
        }
    }
    request = 0;
    if (live && connecting) {
        int r = np_join(live, config.internet ? 90000 : 15000);
        if (r == NP_WAIT) return NP_WAIT;
        if (r == NP_GO) connecting = open = false, host_online_match(0, "in a room");
    }
    if (live && open && !connecting) np_service(live);
    if (live && np_end(live)) {
        std::snprintf(notice, sizeof notice, "%s", np_diagnostic(live));
        leave();
    }
    if (*notice && !open) np_ui_request(join);
    *session = live;
    return NP_GO;
}

extern "C" void np_ui_title(const char *name) { room_title = name; }

extern "C" void host_open_online()
{
    if (!np_live_available() && (port_console.flags & PORT_CONSOLE_ONLINE)) {
        const auto &value = host::online_saved();
        bool guest = value != "off" && value != "on";
        std::snprintf(direct, sizeof direct, "%s", guest && value != "join" ? value.c_str() : "");
        restart_now = false;
        np_ui_request(guest);
    } else np_ui_request(0);
}

extern "C" void np_ui_request(int guest)
{
    join = guest != 0;
    open = true;
}

extern "C" int np_ui_playing() { return live && !connecting; }
extern "C" int np_ui_connecting() { return connecting; }
extern "C" int np_ui_wanted() { return open; }

extern "C" void np_ui_done()
{
    np_discover_close(scanner);
    scanner = nullptr;
    copied_until = 0;
    open = false;
    *notice = 0;
}

namespace {
void copy_value(const char *label, const char *value)
{
    ImGui::PushID(label);
    ImGui::TextDisabled("%s", label);
    ImGuiID id = ImGui::GetID("copy");
    bool copied = copied_id == id && ImGui::GetTime() < copied_until;
    float width = em(5);
    bool inline_copy = room() > ImGui::CalcTextSize(value).x + width + em(1);
    if (inline_copy) ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", value);
    if (inline_copy) ImGui::SameLine(0, em(.75f));
    if (ImGui::Button(copied ? "Copied###copy" : "Copy###copy", {width, 0})) {
        ImGui::SetClipboardText(value);
        copied_id = id;
        copied_until = ImGui::GetTime() + 1.5;
    }
    ImGui::PopID();
}

template<size_t N>
bool entry(const char *label, const char *hint, char (&text)[N])
{
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-em(5) - ImGui::GetStyle().ItemSpacing.x);
    bool enter = ImGui::InputTextWithHint("##code", hint, text, N, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Paste", {em(5), 0})) {
        if (const char *s = ImGui::GetClipboardText()) {
            auto value = host::trim(s);
            if (value.size() < N) std::snprintf(text, N, "%s", value.c_str());
            else std::snprintf(notice, sizeof notice, "The pasted text is too long.");
        }
    }
    ImGui::PopID();
    return enter;
}

bool primary(const char *label, bool enabled = true)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, teal);
    bool click = ImGui::Button(label, {0, em(1.9f)});
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    return click;
}

void banner(const char *title, const char *detail)
{
    float w = room(), inset = em(.95f);
    auto pos = ImGui::GetCursorScreenPos();
    float h = em(3.1f) + ImGui::CalcTextSize(detail, nullptr, false, w - 2 * inset).y;
    card(h, true);
    ImGui::SetCursorScreenPos({pos.x + inset, pos.y + em(.55f)});
    ImGui::PushFont(bold());
    ImGui::TextColored(accent, "%s", title);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos({pos.x + inset, pos.y + em(2.25f)});
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - 2 * inset);
    ImGui::TextDisabled("%s", detail);
    ImGui::PopTextWrapPos();
    ImGui::SetCursorScreenPos({pos.x, pos.y + h});
    ImGui::Dummy({0, em(.25f)});
}

void modes()
{
    auto &io = ImGui::GetIO();
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1) ||
        (!io.WantTextInput && io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ||
                                             ImGui::IsKeyPressed(ImGuiKey_RightArrow)))) join = !join;
    float width = (room() - ImGui::GetStyle().ItemSpacing.x) / 2;
    if (tab("Host", !join, width)) join = false;
    ImGui::SameLine();
    if (tab("Join", join, width)) join = true;
    if (!join && scanner) {
        np_discover_close(scanner);
        scanner = nullptr;
    }
}

void nearby(bool shot)
{
    controls::section_text("Nearby rooms");
    if (!shot && !scanner) scanner = np_discover_open(port, 0);
    NpRoom rooms[32]{};
    int n = np_discover_poll(scanner, rooms, 32);
    if (!n) ImGui::TextDisabled("Searching LAN and Radmin VPN on port %d...", port);
    for (int i = 0; i < n; i++) {
        ImGui::PushID(rooms[i].address);
        if (ImGui::Button("Join")) {
            std::snprintf(direct, sizeof direct, "%s", rooms[i].address);
            launch(true);
        }
        ImGui::SameLine();
        ImGui::TextWrapped("%s    %s", rooms[i].game, rooms[i].address);
        ImGui::PopID();
    }
}

void setup(bool shot)
{
    if (join) {
        banner("Join a room", "Paste a room code or enter the host's address.");
        bool enter = entry("join", "Room code or IP:port", direct);
        if ((primary("Join room", *direct != 0) || enter) && *direct) launch(true);
    } else {
        banner("Host a room", "Start hosting to get a room code, then share it with your players.");
        if (primary("Start hosting")) launch(false);
    }
    ImGui::Spacing();
    controls::section_text("Connection");
    ImGui::Checkbox("Internet play", &internet);
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("%s", internet ? "Public address lookup and automatic port mapping" : "Local network or VPN only");
    ImGui::PopTextWrapPos();
    float width = std::min(room() * .57f, em(17));
    ImGui::SetNextItemWidth(width);
    int pad = controller + 1;
    if (ImGui::SliderInt("Local controller", &pad, 1, HOST_PADS, "Pad %d", ImGuiSliderFlags_AlwaysClamp)) controller = pad - 1;
    if (!join) {
        ImGui::SetNextItemWidth(width);
        ImGui::SliderInt("Input delay", &delay, 0, 12, "%d ticks", ImGuiSliderFlags_AlwaysClamp);
    }
    ImGui::SetNextItemWidth(width);
    if (ImGui::InputInt("UDP port", &port)) {
        port = std::clamp(port, 1, 65534);
        np_discover_close(scanner);
        scanner = nullptr;
        *ip = 0;
    }
    ImGui::Spacing();
    if (join) nearby(shot);
    else if (!shot) {
        address();
        copy_value("Local address", ip);
    }
}

void status_page()
{
    NpTelemetry t{};
    np_telemetry(live, &t);
    bool host = np_is_host(live) != 0;
    char detail[128];
    if (connecting) std::snprintf(detail, sizeof detail, "Waiting for the host to accept your connection.");
    else std::snprintf(detail, sizeof detail, "%u / %d players     %u %s     Seat %d     %s",
                       np_room_players(live), game.players, t.peers, t.peers == 1 ? "peer" : "peers", np_slot(live)+1, t.mode);
    banner(connecting ? "Connecting" : host ? "Hosting" : "Connected", detail);
    char code[64]{};
    int reach = np_join_code(live, code, sizeof code);
    if (reach && (host || connecting)) {
        copy_value(connecting ? "Return code" : "Room code", code);
        ImGui::TextDisabled("%s", reach == 2 ? "Public address" : internet ? "LAN only. Looking up a public address..." : "LAN only");
        if (connecting) ImGui::TextWrapped("If joining stalls, send your return code to the host.");
        else {
            bool enter = entry("peer", "Guest return code (optional)", reply);
            if ((ImGui::Button("Connect peer") || enter) && *reply)
                std::snprintf(notice, sizeof notice, "%s", np_punch(live, reply) ? "Sending UDP probes..." : "Invalid return code for this room.");
        }
    }
    if (host) {
        address();
        copy_value("Local address", ip);
    } else ImGui::TextWrapped("%s", direct);
    ImGui::Spacing();
    controls::section_text("Connection");
    if (t.peers) ImGui::Text("Ping %u ms     Jitter %u ms", t.rtt_ms, t.jitter_ms);
    else ImGui::TextDisabled("Ping unavailable until a peer connects");
    ImGui::TextWrapped("Delay %u ticks     Prediction %u     Rollbacks %u     Resyncs %u",
                       t.delay_ticks, t.pred_window, t.rollbacks, t.resyncs);
}

void legacy()
{
    banner("Play on the next start", host::online_now());
    bool enter = join && entry("legacy", "Host address or IP:port", direct);
    ImGui::Checkbox("Restart now and end this game", &restart_now);
    const char *value = nullptr;
    if (primary(join ? "Join game" : "Host game", !join || *direct) || (enter && *direct)) value = join ? direct : "on";
    ImGui::SameLine();
    if (ImGui::Button("Play alone")) value = "off";
    if (value) {
        if (host::online_apply(value, restart_now)) open = false;
        else std::snprintf(notice, sizeof notice, "Could not restart. Your choice is saved for next time.");
    }
}
} // namespace

extern "C" int np_ui_draw(int shot)
{
    bool rooms = shot || np_live_available();
    bool available = rooms || (port_console.flags & PORT_CONSOLE_ONLINE);
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    if (np_ui_playing()) ImGui::SetNextWindowBgAlpha(.94f);
    ImGui::Begin("Online", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    float width = std::min(room(), em(46));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (room() - width) * .5f);
    ImGui::BeginChild("Panel", {width, 0}, ImGuiChildFlags_NavFlattened);
    controls::title_text("Online");
    const char *name = room_title ? room_title : port_console.game;
    if (name && width > em(9) + ImGui::CalcTextSize(name).x) {
        ImGui::SameLine(0, em(1));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + em(.42f));
        ImGui::TextColored(muted, "%s", name);
    }
    if (!live && available) modes();
    ImGui::Spacing();
    float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("Page", {0, -footer}, ImGuiChildFlags_NavFlattened)) {
        if (*notice) ImGui::TextWrapped("%s", notice);
        if (live) status_page();
        else if (rooms) setup(shot != 0);
        else if (available) legacy();
        else ImGui::TextWrapped("Online play is unavailable for this game or session.");
    }
    ImGui::EndChild();
    ImGui::Separator();
    bool back = !ImGui::GetIO().WantTextInput &&
                (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false));
    if (live && (ImGui::Button(connecting ? "Cancel" : "Leave room") || (connecting && back))) {
        request = 3;
        open = false;
    }
    if (!connecting) {
        if (!live && available && width > em(33)) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Switch tabs with Ctrl + Left / Right or LB / RB");
            ImGui::SameLine(width - em(8));
        } else if (live) ImGui::SameLine(width - em(8));
        else ImGui::SetCursorPosX(width - em(8));
        if (ImGui::Button("Return to game", {em(8), 0}) || back) open = false;
    }
    ImGui::EndChild();
    ImGui::End();
    return open;
}
