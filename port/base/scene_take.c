/* The files of the scene dump being taken, and its bundle (scene_take.h). */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "scene_take.h"
#include "console.h"
#include "host.h"
#include "play_stats.h"
#include "scene_host.h"
#include "scrub_pick.h"

enum { LOOSE_AUTO, LOOSE_ON, LOOSE_OFF };
SceneTake g_take;
static char g_dir[PATH_CAP]; /* --scene-dir */
static int g_loose;          /* --scene-keep-loose */

int take_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--scene-dir")) strcpy_s(g_dir, sizeof g_dir, value);
    else if (!strcmp(arg, "--scene-zip")) g_take.no_zip = !strcmp(value, "off");
    else if (!strcmp(arg, "--scene-keep-loose")) g_loose = !strcmp(value, "on") ? LOOSE_ON : !strcmp(value, "off") ? LOOSE_OFF : LOOSE_AUTO;
    else if (!strcmp(arg, "--scene-clipboard")) scene_clipboard_mode(value);
    else return 0;
    return 1;
}

static int keeps_loose(void)
{
    return g_take.no_zip || g_loose == LOOSE_ON || (g_loose == LOOSE_AUTO && (host_headless() || host_fixed_clock() || g_dir[0]));
}

static int taken(const char *fmt, const char *a, const char *b)
{
    char path[PATH_CAP + 64];
    sprintf_s(path, sizeof path, fmt, a, b);
    return port_file_attributes(path) != INVALID_FILE_ATTRIBUTES;
}

/* Where this dump's files go: <dir>\\<stamp> (<stamp>_N for a second one in one second), or in a working folder that goes
 * once they are in the bundle. 0: no folder. */
int take_base(void)
{
    char path[PATH_CAP], stamp[32];
    sprintf_s(path, sizeof path, "%s", g_dir[0] ? g_dir : host_data_folder());
    if (!g_dir[0]) strcat_s(path, sizeof path, "\\scene_dumps");
    scene_full_path(path, g_take.folder, sizeof g_take.folder);
    if (!scene_make_dir(g_take.folder)) {
        port_log("scene: cannot make the folder %s\n", g_take.folder);
        return 0;
    }
    scene_stamp(stamp, sizeof stamp);
    strcpy_s(g_take.stamp, sizeof g_take.stamp, stamp);
    for (int n = 2; n < 100; n++) { /* (a .state alone: a dump that wrote its state first) */
        if (!taken("%s\\%s.json", g_take.folder, g_take.stamp) && !taken("%s\\%s.state", g_take.folder, g_take.stamp) &&
            !taken("%s\\.staging_%s", g_take.folder, g_take.stamp))
            break;
        sprintf_s(g_take.stamp, sizeof g_take.stamp, "%s_%d", stamp, n);
    }
    g_take.staging[0] = 0;
    sprintf_s(g_take.base, sizeof g_take.base, "%s\\%s", g_take.folder, g_take.stamp);
    if (keeps_loose()) return 1;
    _snprintf_s(g_take.staging, sizeof g_take.staging, _TRUNCATE, "%s\\.staging_%s", g_take.folder, g_take.stamp);
    if (strlen(g_take.staging) + 16 < MAX_PATH && scene_make_dir(g_take.staging)) sprintf_s(g_take.base, sizeof g_take.base, "%s\\dump", g_take.staging);
    else g_take.staging[0] = 0; /* a folder too deep for it: the files stay beside the bundle */
    return 1;
}

static void at_exit(void) { scene_dump_shutdown(0); }

/* What the player heard and felt until now, before this dump's own silence and stall. */
void take_freeze(void)
{
    static int hooked;
    if (!hooked++) atexit(at_exit);
    audio_shot_free(&g_take.shot);
    audio_shot_take(&g_take.shot);
    hitch_snapshot(&g_take.hitch);
}

/* The newest frame was recorded with its draw ids: its native picture replaces the thumbnail, and the id map and the
 * silhouette overlay are written beside it (scrub_pick.h). */
void take_pick_pictures(const char *base, const char *picture, int *bmp)
{
    char path[PATH_CAP];
    if (!scrub_pick_has_frame()) return;
    scrub_pick_headless_select();
    *bmp = scrub_pick_write_bmp(picture, -1);
    if (scrub_pick_selected_count() || host_headless() || !g_take.no_zip) {
        sprintf_s(path, sizeof path, "%s_idmap.bmp", base);
        scrub_pick_write_bmp(path, 1);
        sprintf_s(path, sizeof path, "%s_overlay.bmp", base);
        scrub_pick_write_bmp(path, 0);
    }
}

static void add_file(SceneBundle *b, const char *entry, const char *ext, u32 max)
{
    char path[PATH_CAP + 16];
    sprintf_s(path, sizeof path, "%s%s", g_take.base, ext);
    if (port_file_attributes(path) != INVALID_FILE_ATTRIBUTES) bundle_file(b, entry, path, max);
}

/* Everything the bundle takes, the most telling first; the log is read when it is packed. */
void take_gather(SceneBundle *b, const Json *doc, const DumpState *st, u32 vb, u32 frame, int bmp, int rec)
{
    Json h = {0}, a = {0}, p = {0};
    size_t n = 0;
    char *wav = audio_shot_wav(&g_take.shot, &n);
    scene_prompt_full(&p, doc, st, vb, frame);
    bundle_mem(b, "prompt.txt", p.p, p.n, 1);
    bundle_mem(b, "capture.json", doc->p ? _strdup(doc->p) : NULL, doc->n, 1);
    bundle_common(b, port_log_path(), 1);
    hitch_json(&h, &g_take.hitch);
    bundle_mem(b, "perf/hitches.json", h.p, h.n, 0);
    audio_diag_json(&a, &g_take.shot);
    bundle_mem(b, "audio/audio_diag.json", a.p, a.n, 1);
    bundle_mem(b, "audio/audio.wav", wav, n, 0);
    if (bmp) add_file(b, "screenshot.bmp", ".bmp", (64u << 20));
    if (rec) add_file(b, "input/session.ptrec", ".ptrec", SCENE_INPUT_MAX);
    if (st->have) add_file(b, "state/capture.state", ".state", SCENE_STATE_MAX);
    if (bmp && scrub_pick_has_frame()) {
        add_file(b, "pixel_id/idmap.bmp", "_idmap.bmp", (64u << 20));
        add_file(b, "pixel_id/overlay.bmp", "_overlay.bmp", (64u << 20));
    }
    bundle_cap(b, CAP_STATE, st->have ? "captured" : st->cap);
    bundle_cap(b, CAP_AUDIO, wav ? "captured" : "outside_ring_window");
    bundle_cap(b, CAP_HITCH, g_play_stats > 0 ? "captured" : "disabled_by_flag");
    bundle_cap(b, CAP_INPUT, rec ? "captured" : "disabled_by_flag");
    if (g_take.staging[0]) bundle_staging(b, g_take.staging);
}

/* The bundle whose files are all there: packed now (sync, or a run that is about to end) or on the packing thread. */
int take_pack(int sync)
{
    SceneBundle *b = (SceneBundle *)InterlockedExchangePointer((void *volatile *)&g_take.bundle, NULL);
    if (!b) return 0;
    sync = sync || host_headless() || host_fixed_clock() || scene_dump_stop_due();
    int ok = bundle_finish(b, g_take.clip, !sync);
    free(g_take.clip);
    g_take.clip = NULL;
    return ok;
}

int take_doc(const Json *j, char *path)
{
    FILE *f = NULL;
    sprintf_s(path, PATH_CAP, "%s.json", g_take.base);
    int written = j->p && !fopen_s(&f, path, "wb") && f && fwrite(j->p, 1, j->n, f) == j->n;
    if (f && fclose(f)) written = 0;
    if (!written) port_log("scene: cannot write %s\n", path);
    return written;
}
