/* Rig sanity probe for frame captures: what one draw's screen triangles and bone / world matrices look like, as the
 * "rig" member of a frame.jsonl draw record, which tools/qa/rig_sanity_gate.py judges. Header only, C11, no allocation,
 * nothing from a console or the game. Call it only while a frame is being captured.
 *
 *   RigTris t; rig_tris_begin(&t, target_w, target_h);
 *   rig_tris_add(&t, &a, &b, &c);              each triangle: screen pixels and 1/w
 *   RigMat m; rig_mat_begin(&m);
 *   rig_eval_mat3x4(&m, xf_rows);              3x4, column vectors (GX XF, NV2A vs constants)
 *   rig_eval_mat4x4(&m, world, 1);             4x4, row vectors (D3D D3DMATRIX)
 *   rig_json_fmt(buf, sizeof buf, &t, &m, 0);  "rig":{...}; m NULL where no matrix reaches the GPU
 *
 * The matrix checks do not depend on the game's world unit: axis lengths are compared with each other, and the
 * determinant is divided by their product (Hadamard: 1 for orthogonal axes, 0 for coplanar ones).
 *
 * Nearest existing: pass_dump.h - groups draws into passes by the target pixels they changed; this measures one draw's
 * triangles and matrices with no target readback. */
#ifndef PORT_RIG_PROBE_H
#define PORT_RIG_PROBE_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#define RIG_ZERO_AREA_PX2 0.25
#define RIG_SLIVER_COMPACTNESS 0.015 /* 4 sqrt(3) area / perimeter^2: 1 for equilateral */
#define RIG_NEAR_INV_W 1e-3          /* 1/w in [near, far] is mid-range camera depth: a vertex far off screen */
#define RIG_FAR_INV_W 1e2            /* there is a spike; outside it, ordinary near-plane clipping */
#define RIG_CENTROID_RMS 0.08        /* of the draw's larger side */
#define RIG_DEPTH_FLAT_SD 1e-5

#define RIG_MAT_NAN 1u
#define RIG_MAT_PANCAKE 2u  /* s_max < 1e-7, s_max > 1e5 or s_min / s_max < 0.02 */
#define RIG_MAT_SINGULAR 4u /* axes long enough but |det| / (s0 s1 s2) < 0.05 */
#define RIG_MAT_INVERTED 8u /* det / (s0 s1 s2) < -0.05: a fault only without a matching cull flip (the gate's test) */
#define RIG_MAT_SHEAR 16u   /* two axes within 60 degrees: |ci . cj| / (si sj) > 0.50 */

typedef struct RigVtx {
    float x, y, inv_w;
} RigVtx;

typedef struct RigTris {
    double w, h; /* the target, pixels */
    uint32_t tri_total, tri_zero_area, tri_sliver, nan_inf, coord_spike, guardband_clip, depth_n, centre_n;
    double area_px2, depth_min, depth_max, depth_mean, depth_m2;
    double cx, cy, cm2x, cm2y; /* triangle centroids: running mean and sum of squared differences */
    double box[4];
} RigTris;

typedef struct RigMat {
    uint32_t checked, nan_inf, pancake, singular, inverted, shear;
    double scale_ratio_min, hadamard_det_min, max_axis_cos;
} RigMat;

static inline void rig_tris_begin(RigTris *r, double target_w, double target_h)
{
    RigTris zero = {0};
    *r = zero;
    r->w = target_w;
    r->h = target_h;
}

static inline void rig__vertex(RigTris *r, const RigVtx *v)
{
    double x = v->x, y = v->y, d = v->inv_w, delta;
    if (!r->depth_n) r->box[0] = r->box[2] = x, r->box[1] = r->box[3] = y, r->depth_min = r->depth_max = d;
    if (x < r->box[0]) r->box[0] = x;
    if (y < r->box[1]) r->box[1] = y;
    if (x > r->box[2]) r->box[2] = x;
    if (y > r->box[3]) r->box[3] = y;
    if (d < r->depth_min) r->depth_min = d;
    if (d > r->depth_max) r->depth_max = d;
    delta = d - r->depth_mean;
    r->depth_mean += delta / ++r->depth_n;
    r->depth_m2 += delta * (d - r->depth_mean);
    if (fabs(x - r->w / 2) > 4 * r->w || fabs(y - r->h / 2) > 4 * r->h) {
        if (d >= RIG_NEAR_INV_W && d <= RIG_FAR_INV_W) r->coord_spike++;
        else r->guardband_clip++;
    }
}

static inline void rig_tris_add(RigTris *r, const RigVtx *a, const RigVtx *b, const RigVtx *c)
{
    const RigVtx *v[3];
    double area, p, x, y, dx, dy;
    uint32_t bad = 0;
    v[0] = a, v[1] = b, v[2] = c;
    r->tri_total++;
    for (int i = 0; i < 3; i++) {
        if (isfinite(v[i]->x) && isfinite(v[i]->y) && isfinite(v[i]->inv_w)) rig__vertex(r, v[i]);
        else bad++;
    }
    r->nan_inf += bad;
    /* area and dispersion only for whole triangles in front of the camera */
    if (bad || !(a->inv_w > 0 && b->inv_w > 0 && c->inv_w > 0)) return;
    area = 0.5 * fabs(((double)b->x - a->x) * ((double)c->y - a->y) - ((double)c->x - a->x) * ((double)b->y - a->y));
    p = hypot((double)b->x - a->x, (double)b->y - a->y) + hypot((double)c->x - b->x, (double)c->y - b->y) +
        hypot((double)a->x - c->x, (double)a->y - c->y);
    if (area < RIG_ZERO_AREA_PX2) r->tri_zero_area++;
    else if (6.9282032302755088 * area < RIG_SLIVER_COMPACTNESS * p * p) r->tri_sliver++;
    r->area_px2 += area;
    x = ((double)a->x + b->x + c->x) / 3;
    y = ((double)a->y + b->y + c->y) / 3;
    r->centre_n++;
    dx = x - r->cx, dy = y - r->cy;
    r->cx += dx / r->centre_n;
    r->cy += dy / r->centre_n;
    r->cm2x += dx * (x - r->cx);
    r->cm2y += dy * (y - r->cy);
}

/* One vertex alone, for a draw whose triangles are not known here (its indices stay with the caller): depth, box,
 * spikes and non-finite vertices, no triangle counts. */
static inline void rig_tris_vertex(RigTris *r, const RigVtx *v)
{
    if (isfinite(v->x) && isfinite(v->y) && isfinite(v->inv_w)) rig__vertex(r, v);
    else r->nan_inf++;
}

/* A clip-space position (x, y, w; Direct3D, y up) through a viewport (top-left origin, y down) to target pixels and 1/w.
 * w = 0 gives a non-finite vertex. */
static inline RigVtx rig_clip_vtx(const float p[4], double vx, double vy, double vw, double vh)
{
    RigVtx o;
    double iw = 1.0 / p[3];
    o.x = (float)(vx + (p[0] * iw + 1.0) * 0.5 * vw);
    o.y = (float)(vy + (1.0 - p[1] * iw) * 0.5 * vh);
    o.inv_w = (float)iw;
    return o;
}

/* n vertices, three per triangle. */
static inline void rig_eval_tris(RigTris *r, const RigVtx *v, size_t n, double target_w, double target_h)
{
    rig_tris_begin(r, target_w, target_h);
    for (size_t i = 0; i + 2 < n; i += 3) rig_tris_add(r, v + i, v + i + 1, v + i + 2);
}

static inline double rig_zero_area_ratio(const RigTris *r)
{
    return r->tri_total ? (double)(r->tri_zero_area + r->tri_sliver) / r->tri_total : 0.0;
}

static inline double rig_centroid_rms(const RigTris *r)
{
    return r->centre_n ? sqrt((r->cm2x + r->cm2y) / r->centre_n) : 0.0;
}

/* The triangles' centres sit together in a box far wider than their spread: stray vertices in a large mesh, or a pile. */
static inline int rig_centroid_collapsed(const RigTris *r)
{
    double side = fmax(r->box[2] - r->box[0], r->box[3] - r->box[1]);
    return r->tri_total >= 12 && r->centre_n && rig_centroid_rms(r) < RIG_CENTROID_RMS * side;
}

static inline double rig_depth_sd(const RigTris *r)
{
    return r->depth_n ? sqrt(r->depth_m2 / r->depth_n) : 0.0;
}

static inline int rig_depth_flat(const RigTris *r)
{
    return r->depth_n && rig_depth_sd(r) < RIG_DEPTH_FLAT_SD;
}

static inline void rig_mat_begin(RigMat *m)
{
    RigMat zero = {0};
    *m = zero;
    m->scale_ratio_min = m->hadamard_det_min = 1.0;
}

/* c: the three basis vectors of the linear part. finite: whether the whole matrix is. Returns RIG_MAT_* bits. */
static inline unsigned rig_eval_basis(RigMat *m, const double c[3][3], int finite)
{
    double s[3], lo, hi, ratio, det, had, skew = 0.0;
    unsigned bits = 0;
    m->checked++;
    if (!finite) {
        m->nan_inf++;
        return RIG_MAT_NAN;
    }
    for (int i = 0; i < 3; i++) s[i] = sqrt(c[i][0] * c[i][0] + c[i][1] * c[i][1] + c[i][2] * c[i][2]);
    lo = fmin(s[0], fmin(s[1], s[2]));
    hi = fmax(s[0], fmax(s[1], s[2]));
    ratio = hi > 0 ? lo / hi : 0.0;
    det = c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) - c[1][0] * (c[0][1] * c[2][2] - c[0][2] * c[2][1]) +
          c[2][0] * (c[0][1] * c[1][2] - c[0][2] * c[1][1]);
    had = det / fmax(s[0] * s[1] * s[2], 1e-12);
    if (hi < 1e-7 || hi > 1e5 || ratio < 0.02) bits |= RIG_MAT_PANCAKE;
    else if (fabs(had) < 0.05) bits |= RIG_MAT_SINGULAR;
    if (had < -0.05) bits |= RIG_MAT_INVERTED;
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        double len = s[i] * s[j];
        if (len > 0) skew = fmax(skew, fabs(c[i][0] * c[j][0] + c[i][1] * c[j][1] + c[i][2] * c[j][2]) / len);
    }
    if (skew > 0.50) bits |= RIG_MAT_SHEAR;
    m->pancake += !!(bits & RIG_MAT_PANCAKE);
    m->singular += !!(bits & RIG_MAT_SINGULAR);
    m->inverted += !!(bits & RIG_MAT_INVERTED);
    m->shear += !!(bits & RIG_MAT_SHEAR);
    m->scale_ratio_min = fmin(m->scale_ratio_min, ratio);
    m->hadamard_det_min = fmin(m->hadamard_det_min, had);
    m->max_axis_cos = fmax(m->max_axis_cos, skew);
    return bits;
}

/* 12 floats, three rows of four, translation in the fourth column: the axes are the columns. */
static inline unsigned rig_eval_mat3x4(RigMat *m, const float a[12])
{
    double c[3][3];
    int finite = 1;
    for (int i = 0; i < 12; i++) finite &= !!isfinite(a[i]);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) c[i][k] = a[k * 4 + i];
    return rig_eval_basis(m, (const double (*)[3])c, finite);
}

/* 16 floats, row after row. row_vectors (v * M, D3D): the axes are the rows; else (M * v) the columns. */
static inline unsigned rig_eval_mat4x4(RigMat *m, const float a[16], int row_vectors)
{
    double c[3][3];
    int finite = 1;
    for (int i = 0; i < 16; i++) finite &= !!isfinite(a[i]);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) c[i][k] = row_vectors ? a[i * 4 + k] : a[k * 4 + i];
    return rig_eval_basis(m, (const double (*)[3])c, finite);
}

/* The palettes a vertex program reads relative to its address register (c[a0 + k]): rel[k] and fixed[k] mark the
 * registers of c (n of them, four floats each) it reads that way and directly. Each run of relative reads is one palette:
 * a run of 3 is 3x4 matrices (three rows of four, M * v), a run of 4 or more 4x4 ones whose fourth row is not checked.
 * Its matrices are checked from the run's first register up to a register read directly (other constants), an all-zero
 * matrix (the unused tail), the end of c or max_mats. */
static inline void rig_eval_palette(RigMat *m, const float *c, unsigned n, const unsigned char *rel,
                                    const unsigned char *fixed, unsigned max_mats)
{
    for (unsigned k = 0; k < n; k++) {
        unsigned run = 0, done = 0;
        if (!rel[k] || (k && rel[k - 1])) continue;
        while (k + run < n && rel[k + run]) run++;
        if (run < 3) continue;
        for (unsigned at = k, step = run > 3 ? 4u : 3u; at + 3 <= n && done < max_mats; at += step, done++) {
            int zero = 1, direct = 0;
            for (unsigned i = 0; i < 12; i++) zero &= c[at * 4 + i] == 0.0f;
            for (unsigned i = 0; i < step && at + i < n; i++) direct |= fixed[at + i];
            if (zero || direct) break;
            rig_eval_mat3x4(m, c + at * 4);
        }
    }
}

/* Writes "rig":{...} with no leading comma. inv_w is [min, mean, max, standard deviation] of the finite vertices.
 * Returns the length, or 0 when it did not fit (the record then has no rig member, never half of one). */
static inline int rig_json_fmt(char *out, size_t size, const RigTris *t, const RigMat *m, int ortho)
{
    char mat[320] = "null";
    int n;
    if (m && m->checked)
        snprintf(mat, sizeof mat, "{\"checked\":%u,\"nan_inf\":%u,\"pancake\":%u,\"singular\":%u,\"inverted\":%u,"
                 "\"shear\":%u,\"scale_ratio_min\":%.6g,\"hadamard_det_min\":%.6g,\"max_axis_cos\":%.6g}",
                 m->checked, m->nan_inf, m->pancake, m->singular, m->inverted, m->shear, m->scale_ratio_min,
                 m->hadamard_det_min, m->max_axis_cos);
    n = snprintf(out, size, "\"rig\":{\"ortho\":%s,\"tri_total\":%u,\"tri_zero_area\":%u,\"tri_sliver\":%u,"
                 "\"tri_area_px2\":%.8g,\"inv_w\":[%.8g,%.8g,%.8g,%.8g],\"centroid_px\":[%.8g,%.8g],"
                 "\"centroid_rms_px\":%.8g,\"nan_inf\":%u,\"coord_spike\":%u,\"guardband_clip\":%u,\"mat\":%s}",
                 ortho ? "true" : "false", t->tri_total, t->tri_zero_area, t->tri_sliver, t->area_px2, t->depth_min,
                 t->depth_mean, t->depth_max, rig_depth_sd(t), t->cx, t->cy, rig_centroid_rms(t), t->nan_inf,
                 t->coord_spike, t->guardband_clip, mat);
    if (n > 0 && (size_t)n < size) return n;
    if (size) out[0] = '\0';
    return 0;
}
#endif
