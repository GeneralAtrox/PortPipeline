/* What a scene dump's .json says (scene_dump.c takes the dump; this file writes its text). */
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "console.h"
#include "frame_capture.h"
#include "host.h"
#include "scene_host.h"
#include "scene_json.h"
#include "netplay_ui.h"
#include "session.h"
#include "frame_diag.h"
#include "scene_dump.h"
#include "scene_dump_doc.h"
#include "scrub_pick.h"
#include "rewind_preview.h"

static void strings(Json *j, char *const *list, int n)
{
    json_put(j, "[");
    for (int i = 0; i < n; i++) {
        if (i) json_put(j, ", ");
        json_str(j, list[i], 2048);
    }
    json_put(j, "]");
}

#define DOC_MAX (128u << 10) /* capture.json with its log lines; past it they are left to the log itself */

/* One of the dump's files: where it lies, or its place in the bundle when it is only there (scene_bundle.py unpack puts the
 * folder's name in for <BUNDLE>). */
static const char *where(char *out, const char *base, const char *ext, const char *entry, const DumpState *st)
{
    if (st->packed_only) sprintf_s(out, PATH_CAP, "<BUNDLE>\\%s", entry);
    else sprintf_s(out, PATH_CAP, "%s%s", base, ext);
    return out;
}

static void bundle_command(Json *j, const char *first, const char *zip, const char *rest)
{
    Json c = {0};
    json_put(&c, first);
    json_put(&c, zip);
    json_put(&c, rest);
    json_str(j, c.p, 2048);
    free(c.p);
}

void scene_dump_bundle_json(Json *j, const DumpState *st, int bmp, int rec)
{
    int n = 0;
    if (st->zip) {
        json_put(j, ",\n  \"how_to_reach_bundle\": [\n    ");
        bundle_command(j, "py -3.12 tools/scene_dump_states.py --bundle \"", st->zip, "\" --exe <port.exe> --disc <GAME_MEDIA>");
        json_put(j, ",\n    ");
        bundle_command(j, "py -3.12 port/tools/scene_bundle.py inspect \"", st->zip, "\"");
        if (st->frame) json_put(j, ",\n    "), bundle_command(j, "py -3.12 port/tools/frame_capture_view.py \"", st->zip, "\"");
        json_put(j, "\n  ],\n  \"bundle_files\": {");
        const struct { int have; const char *key, *entry; } files[] = {
            {1, "hitches", "perf/hitches.json"},       {1, "audio_diag", "audio/audio_diag.json"},
            {1, "log", "logs/port.log"},               {1, "build", "config/build.json"},
            {bmp, "screenshot", "screenshot.bmp"},     {st->have, "state", "state/capture.state"},
            {rec, "input_recording", "input/session.ptrec"}, {st->frame, "frame_capture", "frame/summary.json"},
            {st->sound && st->sound->frames, "audio_wav", "audio/audio.wav"}};
        for (int i = 0; i < (int)(sizeof files / sizeof files[0]); i++)
            if (files[i].have) json_f(j, "%s\n    \"%s\": \"%s\"", n++ ? "," : "", files[i].key, files[i].entry);
        json_put(j, "\n  }");
    }
    if (st->hitch) json_put(j, ",\n  \"hitch_summary\": "), hitch_summary_json(j, st->hitch);
    if (st->sound)
        json_f(j, ",\n  \"audio_summary\": {\"seconds\":%.3f,\"rms\":%.6f,\"peak\":%.6f,\"gaps\":%u}",
               st->sound->rate ? (double)st->sound->frames / st->sound->rate : 0.0, st->sound->rms, st->sound->peak, st->sound->gaps_seen);
}

void scene_dump_document(Json *j, const char *base, u32 frame, int bmp, int rec, const DumpState *st, int age)
{
    char exe[PATH_CAP], env[PATH_CAP], path[PATH_CAP], rdir[PATH_CAP];
    const FrameInfo *hist = frame_history(age, NULL);
    u32 vb = hist ? rewind_preview_vblank(age) : port_vblank_count();
    int argc = 0;
    char *const *argv = host_args(&argc);
    PortView v;
    scene_exe_path(exe, sizeof exe);
    where(rdir, base, "_replay", "replay", st);
    json_put(j, "{\n  \"format\": \"dcport_scene_dump_v1\", \"schema_rev\": " SCENE_DUMP_SCHEMA_REV_TEXT ",\n  \"task\": ");
    Json task = {0};
    json_f(&task, "%s", port_console.game);
    for (u32 i = 0; i < scene_task_count; i++) {
        const SceneField *f = scene_field(scene_task_keys[i]);
        if (!f) continue;
        json_f(&task, "%s%s ", i ? "; " : ": ", f->key);
        scene_field_value(&task, f, 1);
    }
    json_str(j, task.p, 4096);
    free(task.p);
    json_put(j, ",\n  \"problem\": \"\"");
    sprintf_s(path, sizeof path, "%s.bmp", base);
    frame_diag_json(j, age, bmp ? path : NULL);
    scene_last_crash(j, port_log_path(), NULL);
    scrub_pick_write_json(j, 0, !hist || rewind_preview_native(age));
    json_put(j, ",\n  \"how_to_reach\": [\n    ");
    if (st->have) {
        char *cmd = scene_state_command(where(path, base, ".state", "state\\capture.state", st), rdir, vb);
        json_str(j, cmd, 8192);
        free(cmd);
        json_f(j, ",\n    \"Load state at vblank %u%s. Replay from boot below verifies the result.\",\n    ",
               st->vblank, port_console.flags & PORT_CONSOLE_STATE_REPLAY ? " via boot replay" : "");
    } else if (st->why) {
        json_f(j, "\"No save state with this dump (%s): the replay below reaches the frame.\",\n    ", st->why);
    }
    if (rec) {
        char *cmd = scene_replay_command(where(path, base, ".ptrec", "input\\session.ptrec", st), rdir, frame, vb);
        json_str(j, cmd, 8192);
        free(cmd);
        if (port_console.no_replay) {
            json_put(j, ",\n    \"Real-clock approximation. See replay limitation.\", ");
            json_str(j, port_console.no_replay, 256);
        }
    } else {
        json_put(j, "\"No session recording (--record off, or it was cut short): reach the scene by playing.\"");
    }
    json_put(j, ",\n    ");
    json_str(j, "Play it live: build.command_line.", 64);
    json_put(j, "\n  ]");
    scene_dump_bundle_json(j, st, bmp, rec);
    json_put(j, ",\n  \"scene\": {\n");
    json_f(j, "    \"vblank\": %u,\n    \"frame\": %u,\n    \"pad_reads\": %u,\n    \"replaying\": %s", vb,
           frame, hist ? hist->reads : session_reads(), session_replaying() && !g_scrub_replaying ? "true" : "false");
    for (u32 i = 0; i < scene_field_count; i++) {
        json_f(j, ",\n    \"%s\": ", scene_fields[i].key);
        scene_field_value(j, &scene_fields[i], 0);
    }
    if (hist) json_f(j, ",\"historical\":true,\"log_offset\":%llu,\"thumbnail\":\"%s\"", hist->log_offset,
                     rewind_preview_native(age) ? "native (capture_resolution)" : "320x180");
    else console_scene_extra(j); /* the console's own state (a Saturn's VDP registers) */
    json_put(j, "\n  },\n  \"files\": {\n    \"root\": ");
    json_str(j, scene_root, PATH_CAP);
    json_put(j, ",\n    \"read\": ");
    scene_file_list(j, 0);
    json_put(j, ",\n    \"edit\": ");
    scene_file_list(j, 1);
    json_put(j, ",\n    \"note\": \"edit is a suggestion: trim it. Never hand-edit decompiled (readable) C.\"\n  },\n");
    json_put(j, "  \"capture\": {\n    \"json\": ");
    json_str(j, where(path, base, ".json", "capture.json", st), PATH_CAP);
    json_put(j, ",\n    \"screenshot\": ");
    json_str(j, bmp ? where(path, base, ".bmp", "screenshot.bmp", st) : "", PATH_CAP);
    json_put(j, ",\n    \"recording\": ");
    json_str(j, rec ? where(path, base, ".ptrec", "input\\session.ptrec", st) : "", PATH_CAP);
    json_put(j, ",\n    \"state\": ");
    json_str(j, st->have ? where(path, base, ".state", "state\\capture.state", st) : "", PATH_CAP);
    if (st->have)
        json_f(j, ",\n    \"state_vblank\": %u,\n    \"state_bytes\": %u,\n    \"state_note\": \"evidence for the fix: the card that "
                  "closes this dump's U entry deletes it (tools/scene_dump_states.py --delete); the .json, .ptrec and .bmp stay\"",
               st->vblank, st->bytes);
    json_put(j, ",\n    \"replay_folder\": ");
    json_str(j, rdir, PATH_CAP);
    if (!hist && (port_console.flags & PORT_CONSOLE_FCAP)) {
        json_put(j, ",\n    \"frame_capture\": ");
        json_str(j, where(path, base, "_frame", "frame", st), PATH_CAP);
        json_put(j, ",\"frame_capture_note\":\"Next frame. Inspect with port/tools/frame_capture_view.py.\"");
    }
    json_put(j, ",\n    \"log\": ");
    json_str(j, port_log_path()[0] ? scene_full_path(port_log_path(), path, sizeof path) : "", PATH_CAP);
    json_put(j, "\n  },\n  \"build\": {\n    \"version\": ");
    json_str(j, port_console.version, 256);
    json_put(j, ",\n    \"exe\": ");
    json_str(j, exe, PATH_CAP);
    json_put(j, ",\n    \"command_line\": ");
    json_str(j, scene_command_line(), 8192);
    json_put(j, ",\n    \"arguments\": ");
    strings(j, argv + 1, argc - 1); /* the defaults, the saved settings, then the command line (host_main.cpp) */
    json_put(j, ",\n    \"launcher\": ");
    json_str(j, scene_env("PHANGRADE_SETTINGS", env, sizeof env) ? "Phangrade" : "", 16);
    json_put(j, "\n  },\n  \"host\": {\n    \"input_devices\": [");
    for (int i = 0; i < input_device_count(); i++) {
        if (i) json_put(j, ", ");
        json_str(j, input_device_desc(i), 256);
    }
    console_view(&v);
    json_f(j, "],\n    \"output\": \"%ux%u\",\n    \"frame_size\": \"%ux%u\",\n    \"window\": ", v.out_w, v.out_h,
           v.frame_w, v.frame_h);
    json_str(j, v.headless ? "headless" : host_window_state(), 32);
    json_f(j, ",\n    \"present\": \"%s\",\n    \"frames_a_second\": %.1f,\n", v.interp ? "interp" : "tick",
           (double)v.presented_fps);
    if (!hist) {
        u32 before = j->n;
        scene_log_lists(j, port_log_path(), "    ");
        if (j->n > DOC_MAX) {
            j->n = before;
            json_put(j, "\"log_warnings\":[],\"log_tail\":[],\"log_truncated\":true");
        }
    } else json_put(j, "\"log_warnings\":[],\"log_tail\":[]");
    json_put(j, "\n  }");
    scene_netplay_json(j);
}
