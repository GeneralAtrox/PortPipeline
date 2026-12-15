/* The parts of a scene dump that scene_dump_doc.c writes for scene_dump.c. */
#ifndef PORT_SCENE_DUMP_DOC_H
#define PORT_SCENE_DUMP_DOC_H

#include "base.h"
#include "scene_json.h"

#define PATH_CAP 520u
typedef struct {
    int have;                        /* 1: <base>.state written */
    u32 vblank, bytes; const char *why; /* none: why */
} DumpState;

/* <base>.json's text: the dumped frame, how to reach it again, the files and the build. */
void scene_dump_document(Json *j, const char *base, u32 frame, int bmp, int rec, const DumpState *st, int age);

#endif
