#ifndef SAT_WALK_H
#define SAT_WALK_H

/* start + span * i / den for i = 0, 1, 2.. without a divide per step: the same truncated values as that expression */
typedef struct {
    int at, sign, whole, part, left, den;
} Walk;

static __inline void walk_start(Walk *w, int start, int span, int den)
{
    int a = span < 0 ? -span : span;
    w->at = start;
    w->sign = span < 0 ? -1 : 1;
    w->whole = a / den;
    w->part = a % den;
    w->left = 0;
    w->den = den;
}

static __inline void walk_next(Walk *w)
{
    int up = w->whole;
    w->left += w->part;
    if (w->left >= w->den) {
        w->left -= w->den;
        up++;
    }
    w->at += w->sign * up;
}

/* VDP1 scaled sprites sample the centre of each reduced dot. When
 * expanding, walk between the two endpoint texels, rounding nearest
 * with an exact tie going to the earlier texel. */
static __inline void walk_texture(Walk *w, int size, int dots, int scaled)
{
    if (!scaled) walk_start(w, 0, size, dots);
    else if (dots > size && size > 0) {
        walk_start(w, 0, size - 1, dots - 1);
        w->left = (dots - 2) / 2;
    } else {
        walk_start(w, size / 2 / dots, size, dots);
        w->left = size / 2 % dots;
    }
}

#endif
