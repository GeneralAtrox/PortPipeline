/* VDP1's erase: EWDR over the window EWLR (upper left) to EWRR (lower right) of a framebuffer.
 *
 * Nearest existing: sat_wide.c's sat_wide_erase - the wide twin's, with another row length and its own edges. */
#ifndef SAT_V1_ERASE_H
#define SAT_V1_ERASE_H

#include <emmintrin.h>
#include "sat.h"

enum { SAT_V1_COLS = 512, SAT_V1_ROWS = 256 };
typedef struct { u32 data, x0, y0, x1, y1; } SatV1Window; /* dots x0 <= x < x1, lines y0 <= y <= y1, as the registers give them */

static __inline SatV1Window sat_v1_window(const u8 *reg)
{
    u32 ul = (u32)reg[8] << 8 | reg[9], lr = (u32)reg[10] << 8 | reg[11];
    SatV1Window w = {(u32)reg[6] << 8 | reg[7], ((ul >> 9) & 0x3fu) * 8u, ul & 0x1ffu, ((lr >> 9) & 0x7fu) * 8u, lr & 0x1ffu};
    return w;
}

/* the window's bytes [*a, *b) of framebuffer line y, 0 for none: always whole 16-byte pieces, as x moves in 8 dots */
static __inline int sat_v1_window_row(const SatV1Window *w, u32 y, u32 *a, u32 *b)
{
    *a = w->x0 * 2u;
    *b = (w->x1 < SAT_V1_COLS ? w->x1 : SAT_V1_COLS) * 2u;
    return y >= w->y0 && y <= w->y1 && y < SAT_V1_ROWS && *a < *b;
}

static __inline void sat_v1_window_fill(u8 *fb, const SatV1Window *w)
{
    __m128i dots = _mm_set1_epi16((short)(u16)(w->data << 8 | w->data >> 8)); /* big-endian in memory */
    u32 a, b;
    for (u32 y = w->y0; sat_v1_window_row(w, y, &a, &b); y++)
        for (u8 *p = fb + y * 1024u + a, *end = fb + y * 1024u + b; p < end; p += 16) _mm_storeu_si128((__m128i *)p, dots);
}

#endif
