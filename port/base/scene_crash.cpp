// Correlate the newest crash artifacts with the run's own log, including
// rotated logs. The stopped process has no initialized guest or replay args,
// so prefer the exact command saved by game_log_end.c.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>
#include "host_internal.hpp"
extern "C" {
#include "scene_json.h"
#include "scene_host.h"
}

namespace {
namespace fs = std::filesystem;
using Time = fs::file_time_type;
using namespace std::chrono_literals;

struct Artifact {
    fs::path file;
    Time time{};
};

std::string utf8(const fs::path &path)
{
    char text[2048];
    port_utf8(path.c_str(), text, sizeof text);
    return text;
}

void inspect(const fs::path &dir, Artifact (&files)[3], std::vector<Artifact> &logs)
{
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto &p = it->path();
        auto ext = p.extension();
        int i = ext == L".ptrec" ? 0 : ext == L".dmp" ? 1 : ext == L".stop" ? 2 : -1;
        if (i < 0 && ext != L".log") continue;
        if ((i == 0 || i == 1) && p.filename().native().rfind(L"crash-", 0) != 0) continue;
        auto time = it->last_write_time(ec);
        if (ec) { ec.clear(); continue; }
        if (i < 0) logs.push_back({p, time});
        else if (files[i].file.empty() || files[i].time < time) files[i] = {p, time};
    }
}

unsigned end_blank(const fs::path &path)
{
    FILE *f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return 0;
    char magic[8];
    unsigned n, vb = 0;
    bool ok = fread(magic, 8, 1, f) && !memcmp(magic, "PORTREC1", 8);
    for (int i = 0; ok && i < 5; i++) // header, then PAD, TIMER, RTC and SAVES
        ok = fread(&n, 4, 1, f) && !_fseeki64(f, n, SEEK_CUR);
    if (ok && fread(&n, 4, 1, f) && !fread(&vb, 4, 1, f)) vb = 0;
    fclose(f);
    return vb;
}

std::string tail(const fs::path &log, unsigned bytes)
{
    u32 size = 0;
    char *p = scene_read_file(utf8(log).c_str(), bytes, &size);
    std::string out(p ? p : "", size);
    free(p);
    return out;
}

void field(Json *j, const char *key, const std::string &value)
{
    if (value.empty()) return;
    json_f(j, ",\"%s\":", key);
    json_str(j, value.c_str(), 4096);
}

// The newest crash's recording, dump and stop file, only those of one moment (stopped: and of this run's end); its time,
// or min for none.
Time pick(const char *log, bool stopped, Artifact (&files)[3], std::vector<Artifact> &logs, fs::path &current)
{
    auto root = host::logs_dir();
    inspect(root, files, logs);
    std::error_code ec;
    current = fs::absolute(fs::path(log ? log : ""), ec);
    if (!ec && current.has_parent_path() && current.parent_path() != root)
        inspect(current.parent_path(), files, logs);
    Time latest = Time::min();
    for (const auto &a : files) if (!a.file.empty()) latest = std::max(latest, a.time);
    if (latest == Time::min()) return latest;
    if (stopped) {
        Time end = fs::last_write_time(current, ec);
        if (!ec && end > latest + 20s) for (auto &a : files) a.file.clear();
    }
    for (auto &a : files)
        if (!a.file.empty() && latest - a.time > 15s) a.file.clear();
    return latest;
}
}

extern "C" u32 scene_crash_files(const char *log, char out[3][520])
{
    Artifact files[3];
    std::vector<Artifact> logs;
    fs::path current;
    pick(log, true, files, logs, current);
    for (int i = 0; i < 3; i++) strncpy_s(out[i], 520, files[i].file.empty() ? "" : utf8(files[i].file).c_str(), _TRUNCATE);
    u32 vb = files[0].file.empty() ? 0 : end_blank(files[0].file);
    return vb ? vb : ~0u;
}

extern "C" void scene_last_crash(Json *j, const char *log, const char *kind)
{
    Artifact files[3];
    std::vector<Artifact> logs;
    fs::path current;
    Time latest = pick(log, kind != nullptr, files, logs, current);
    if (!kind && latest == Time::min()) return;
    auto &rec = files[0].file;
    auto &stop = files[2].file;
    std::string reason = kind ? kind : "fault", command, contents;
    if (!stop.empty()) {
        std::istringstream text(tail(stop, 512));
        text >> reason;
    }
    u32 vb = rec.empty() ? 0 : end_blank(rec);
    if (kind) contents = tail(current, 65536);
    else {
        for (const auto &a : logs) {
            if (a.time < latest - 20s || a.time > latest + 20s) continue;
            auto data = tail(a.file, 65536);
            if (!rec.empty() && data.find(utf8(rec.filename())) == std::string::npos &&
                data.find("call stack (") == std::string::npos) continue;
            contents = std::move(data);
            if (!rec.empty() && contents.find(utf8(rec.filename())) != std::string::npos) break;
        }
    }
    std::vector<std::string> stack;
    std::istringstream lines(contents);
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto pos = line.find("stack (");
        if (pos != std::string::npos && (pos = line.find("):", pos)) != std::string::npos) {
            std::istringstream words(line.substr(pos+2));
            std::vector<std::string> addresses;
            for (std::string s; words >> s && s.size() == 8 && s.find_first_not_of("0123456789abcdefABCDEF") == s.npos;)
                addresses.push_back(s);
            if (line.find("innermost last") != line.npos) std::reverse(addresses.begin(), addresses.end());
            if (!addresses.empty()) stack = std::move(addresses);
        }
        if (line.rfind("diag: fault at vblank ", 0) == 0) sscanf_s(line.c_str(), "diag: fault at vblank %u", &vb);
        if (line.find("replay to the last frame") != line.npos && (pos = line.find("): \"")) != line.npos)
            command = line.substr(pos+3);
    }
    if (command.empty() && vb && !kind && !rec.empty()) {
        auto folder = rec.parent_path() / (rec.stem().wstring()+L"_replay");
        char *cmd = scene_replay_command(utf8(rec).c_str(), utf8(folder).c_str(), vb, vb);
        if (cmd) command = cmd;
        free(cmd);
    }
    json_put(j, ",\n  \"last_crash\":{\"kind\":");
    json_str(j, reason.c_str(), 96);
    json_f(j, ",\"vblank\":%u,\"stack\":[", vb);
    for (size_t i = 0; i < stack.size() && i < 12; i++) json_f(j, "%s\"%s\"", i ? "," : "", stack[i].c_str());
    json_put(j, "]");
    field(j, "ptrec", utf8(rec));
    field(j, "dmp", utf8(files[1].file));
    field(j, "stop", utf8(stop));
    field(j, "replay_cmd", command);
    json_put(j, "}");
}
