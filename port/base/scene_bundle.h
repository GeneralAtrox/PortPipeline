/* scene_bundle.c: a scene dump as one file to send, <stamp>-v<vertical blank>.zip: the prompt, the picture, the save state,
 * the input, the frame draw by draw, the last seconds of sound, the long ticks, the logs and the build, with manifest.json
 * saying what is there, what is not and why. scene_dump.c names what goes in; packing runs on a slow thread of its own,
 * or at once for a check run or a run that is ending. Every text is scrubbed on its way in (scene_redact.h).
 * Nearest existing: scene_dump.c's loose files - seven files and a folder, no logs or sound, useless on another PC. */
#ifndef SCENE_BUNDLE_H
#define SCENE_BUNDLE_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif
#define SCENE_ZIP_MAX (64u << 20)   /* a bundle at most; what did not fit is in the manifest's truncations */
#define SCENE_FRAME_MAX (24u << 20) /* the draw-by-draw frame's part of it */
#define SCENE_STATE_MAX (32u << 20)
#define SCENE_INPUT_MAX (8u << 20)
#define SCENE_CRASH_MAX (16u << 20)

enum { BUNDLE_LIVE, BUNDLE_PAUSED, BUNDLE_HISTORY, BUNDLE_CRASH };
/* What the manifest says of each part: "captured", or why there is none: "unsupported_console", "disabled_by_flag",
 * "paused_immediate", "history_scrub", "timeout", "outside_ring_window", "budget_exceeded", "not_applicable", "failed" (the
 * log says why), "partial_exit" (the run ended before the frame was over). */
enum { CAP_STATE, CAP_FRAME, CAP_PIXEL, CAP_AUDIO, CAP_HITCH, CAP_INPUT, CAP_DUMP, CAP_COUNT };

typedef struct SceneBundle SceneBundle;
/* The bundle <dir>\<stamp>-v<vb>.zip (vb ~0: unknown). NULL: no memory. Entries go in in the order they are added, so the
 * ones that matter most come first. */
SceneBundle *bundle_begin(int kind, const char *dir, const char *stamp, u32 vb, u32 frame);
const char *bundle_path(const SceneBundle *b);
void bundle_mem(SceneBundle *b, const char *entry, char *data, size_t n, int text); /* takes data (malloc'd); text: scrubbed */
void bundle_file(SceneBundle *b, const char *entry, const char *path, u32 max);     /* read when packed; over max: left out */
void bundle_text(SceneBundle *b, const char *entry, const char *path);              /* a settings or context file, scrubbed */
void bundle_log(SceneBundle *b, const char *entry, const char *path, u32 tail);     /* tail 0: its start, faults and end */
void bundle_frame(SceneBundle *b, const char *dir);                                 /* a frame capture's folder */
void bundle_cap(SceneBundle *b, int cap, const char *word);
void bundle_staging(SceneBundle *b, const char *dir); /* deleted with its files once the archive is whole */
/* Packs and frees b; clip: the prompt for the clipboard (copied; NULL: none), sent with the archive's path and size. 1 when
 * it is whole, or handed to the packing thread (async). */
int bundle_finish(SceneBundle *b, const char *clip, int async);
int bundle_busy(void);        /* the packing thread is at work */
void bundle_wait(u32 ms);     /* for it, before the process ends */

/* scene_bundle_info.c: the build and PC, the settings, Phangrade's context, the log and the co-op partners' logs. live: the
 * game is running in this process (0: the stopped screen, which has no window of the game's to ask). */
void bundle_common(SceneBundle *b, const char *log, int live);
#ifdef __cplusplus
}
#endif
#endif
