/* Single render thread. Bracket exactly one frame per request. The first
 * capture establishes a baseline, subsequent captures compare with the last.
 * Guard vertex gathering at the submission site with scene_radar_active. */
#ifndef SCENE_RADAR_H
#define SCENE_RADAR_H
#include <stdint.h>
#include <stddef.h>

enum { RADAR_SAMPLES = 32, RADAR_TOP = 16 };
extern int scene_radar_active;
void scene_radar_begin_frame(void);
void scene_radar_end_frame(void);

/* Stable draw key, corresponding camera-space vertices, screen edges
 * (left,top,right,bottom) and representative depth. Caller retains storage.
 * moving = RMS displacement after camera compensation, in input units. */
void scene_radar_record_draw(uint32_t tag, const float xyz[][3], unsigned count,
                             const float box[4], float depth);
/* Completed frame as {"objects":[...]}, movers first. Returns bytes excluding
 * NUL, or zero and an empty string on insufficient space. */
size_t scene_radar_format_json(char *buf, size_t cap);

/* Submission helpers. Include both endpoints, without overflowing on x86. */
static inline unsigned scene_radar_index(unsigned i, unsigned count)
{
    return count <= RADAR_SAMPLES ? i : (unsigned)((uint64_t)i * (count - 1) / (RADAR_SAMPLES - 1));
}

/* Up to 32 sampled (X*f,Y*f,W) points. Screen = offset + scale * XY/W
 * in the 320x240 QA image. Clip edges are in the same coordinates. */
typedef struct RadarView {
    float x, y, sx, sy, left, top, right, bottom;
} RadarView;
void scene_radar_project(uint32_t tag, const float points[][3], unsigned n, RadarView view);
#endif
