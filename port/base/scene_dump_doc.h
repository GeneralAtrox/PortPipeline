/* The parts of a scene dump that scene_dump_doc.c writes for scene_dump.c. */
#ifndef PORT_SCENE_DUMP_DOC_H
#define PORT_SCENE_DUMP_DOC_H

#include "base.h"
#include "scene_json.h"
#include "play_hitch.h"
#include "audio_ring.h"

#define PATH_CAP 520u
typedef struct {
    int have;                        /* 1: <base>.state written */
    u32 vblank, bytes;
    const char *why, *cap;           /* none: why, in words and as the manifest's (scene_bundle.h) */
    const char *zip;                 /* the bundle, or NULL */
    int packed_only, frame;          /* the files are only in it; the next frame is recorded */
    const HitchLog *hitch;           /* as they were when the dump was asked for */
    const AudioShot *sound;
} DumpState;

/* <base>.json's text: the dumped frame, how to reach it again, the files and the build. */
void scene_dump_document(Json *j, const char *base, u32 frame, int bmp, int rec, const DumpState *st, int age);
/* "how_to_reach_bundle", "bundle_files", "hitch_summary" and "audio_summary" */
void scene_dump_bundle_json(Json *j, const DumpState *st, int bmp, int rec);
/* scene_prompt.c: the clipboard's prompt (malloc'd, under 2,500 bytes with the bundle's path) and prompt.txt */
char *scene_prompt_clip(const Json *doc, const DumpState *st, u32 vb, u32 frame);
void scene_prompt_full(Json *out, const Json *doc, const DumpState *st, u32 vb, u32 frame);
/* scene_poke.c */
int scene_poke_option(const char *arg, const char *value);
void scene_poke_poll(void);

#endif
