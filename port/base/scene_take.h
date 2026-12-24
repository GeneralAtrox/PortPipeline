/* scene_take.c: the scene dump being taken (scene_dump.c): where its files go, the sound and long ticks kept when it was
 * asked for, and the bundle it becomes (scene_bundle.h).
 * Nearest existing: scene_dump.c - says when each step is taken; split from it to keep both readable. */
#ifndef SCENE_TAKE_H
#define SCENE_TAKE_H
#include "scene_bundle.h"
#include "scene_dump_doc.h"

typedef struct SceneTake {
    char folder[PATH_CAP], stamp[40]; /* the dumps' folder, this one's name */
    char staging[PATH_CAP];           /* its working folder, gone once the bundle is whole ("": the files stay) */
    char base[PATH_CAP];              /* its files' path, without the extension */
    HitchLog hitch;                   /* as they were when it was asked for */
    AudioShot shot;
    SceneBundle *volatile bundle;     /* waits for its frame */
    char *clip;                       /* and the clipboard's prompt with it */
    int no_zip;                       /* --scene-zip off */
} SceneTake;
extern SceneTake g_take;

int take_option(const char *arg, const char *value); /* --scene-dir, --scene-zip, --scene-keep-loose, --scene-clipboard; 0: not ours */
void take_freeze(void);
int take_base(void);
void take_pick_pictures(const char *base, const char *picture, int *bmp);
int take_doc(const Json *j, char *path); /* <base>.json; path: PATH_CAP bytes, set to it */
void take_gather(SceneBundle *b, const Json *doc, const DumpState *st, u32 vb, u32 frame, int bmp, int rec);
int take_pack(int sync);
int scene_dump_stop_due(void); /* scene_dump.c: --stop-at is reached */
#endif
