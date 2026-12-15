/* The parts of a scene dump that stand alone (scene_dump.h): the commands it and the game log print to reach a frame
 * again, by replaying the recording or by loading the dump's save state, and its netplay member.
 *
 * Nearest existing: base/scene_dump.c - writes the dump these commands go in; split from it to keep both readable. */
#include "base.h"
#include "console.h"
#include "scene_host.h"
#include "scene_json.h"
#include "scene_dump.h"
#include "netplay_ui.h"

#define PATH_CAP 520u

/* An argument for the replay command: this run's option and value, if it had one (a file: absolute, for any folder). */
void scene_carry(Json *c, const char *opt, int file)
{
    char full[PATH_CAP];
    const char *v = host_arg(opt);
    if (v) json_f(c, file ? " %s \"%s\"" : " %s %s", opt, file ? scene_full_path(v, full, sizeof full) : v);
}

/* The command that replays the recording rec to the frame presented at vertical blank stop, as plain text (the caller
 * frees it); the game log (game_log.c) prints it after a crash. */
char *scene_replay_command(const char *rec, const char *rdir, u32 frame, u32 stop)
{
    Json c = {0};
    char exe[PATH_CAP];
    scene_exe_path(exe, sizeof exe);
    json_f(&c, "\"%s\"", exe);
    PortView v;
    console_view(&v);
    console_replay_args(&c, 0); /* the console's own options before the replay (the disc) */
    json_f(&c, " --replay \"%s\"%s --present tick --headless --size %ux%u", rec, port_console.no_replay ? "" : " --fixed-clock 1",
           v.out_w, v.out_h);
    if (v.warp) json_put(&c, " --warp");
    console_replay_args(&c, 1); /* and after it */
    json_f(&c, " --record off --seconds %u --stop-at %u --log \"%s\\port.log\" --dump-dir \"%s\" --dump-frames %u",
           stop / (port_console.replay_fps ? port_console.replay_fps : 150u) + 60u, stop, rdir, rdir, frame);
    return c.p;
}

/* The command that loads the dump's state and dumps the frame at vertical blank vb again into rdir (the state route) */
char *scene_state_command(const char *state, const char *rdir, u32 vb)
{
    Json c = {0};
    char exe[PATH_CAP];
    PortView v;
    scene_exe_path(exe, sizeof exe);
    console_view(&v);
    json_f(&c, "\"%s\"", exe);
    console_replay_args(&c, 0);
    json_f(&c, " --state-load \"1:%s\"%s --present tick --headless --size %ux%u", state, port_console.no_replay ? "" : " --fixed-clock 1",
           v.out_w, v.out_h);
    if (v.warp) json_put(&c, " --warp");
    console_replay_args(&c, 1);
    json_f(&c, " --record off --seconds %u --scene-state off --scene-dir \"%s\" --scene-dump-at %u --stop-at %u --log \"%s\\state.log\"",
           port_console.flags & PORT_CONSOLE_STATE_REPLAY ? vb / (port_console.replay_fps ? port_console.replay_fps : 150u) + 60u : 120u,
           rdir, vb, vb, rdir);
    return c.p;
}

/* The dump's last member, closing the document. */
void scene_netplay_json(Json *j)
{
    NpTelemetry net;
    np_telemetry(np_current(), &net);
    json_f(j, ",\n  \"netplay\":{\"mode\":\"%s\",\"peers\":%u,\"rtt_ms\":%u,\"jitter_ms\":%u,"
           "\"loss_pct\":%u,\"delay_ticks\":%u,\"pred_window\":%u,\"rollbacks\":%u,\"resyncs\":%u}\n}\n",
           net.mode, net.peers, net.rtt_ms, net.jitter_ms, net.loss_pct, net.delay_ticks, net.pred_window, net.rollbacks, net.resyncs);
}
