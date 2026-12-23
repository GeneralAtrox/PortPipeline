/* The pace check's recorder (--pace-record FILE): one CSV row per game tick, written by the console kit at the end of
 * its tick: the tick number, the vertical blank, the machine's clock, the game's own clock words (--pace-watch
 * ADDR:TYPE[,..], TYPE f64 f32 u32 s32 u16 u8) and the camera of the main 3D scene. Off by default: until
 * --pace-record names a file nothing here runs, and the kits' hooks return at once.
 *
 * The camera, without game code: for each draw the kit hands over (object-space positions and the clip positions the
 * draw made of them), the 4x4 clip matrix M (clip = [p 1] M) is fitted by least squares. Its w column is the view
 * direction in that draw's object space, and the point that maps to x = y = w = 0 is the eye. Draws that one matrix
 * fits are pooled first, so flat pieces (terrain patches, walls) drawn with the world's matrix solve it together.
 * Pools that share one view direction form a group; each tick writes the twelve largest groups (by samples), largest
 * first. Static world geometry has no rotation of its own, so the world's camera is one of them, followed tick to tick
 * by tools/pace_compare.py (the track that stays continuous and carries the most samples); a moving object turns its
 * own copy away from it. Skinned draws fit no matrix
 * (residual), draws of under five vertices and screen-space draws (no w column) are left out.
 *
 * Nearest existing: rig_probe.h - checks one draw's matrices for faults during a frame capture; it neither recovers a
 * camera nor records a run. play_stats.c records frame times, not the game's state. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pace_rec.h"

#define WATCH_MAX 8u
#define DRAW_MAX 1024u
#define POOL_MAX 64u
#define SAMPLE_MAX (DRAW_MAX * PACE_SAMPLES)
#define POOL_REFIT (32u * PACE_SAMPLES) /* past this many samples a pool's matrix is kept, not refitted */
#define GROUPS 12u /* camera candidates written per tick: the largest direction groups, largest first */
#define SAME_DIR 0.99998 /* cos 0.36 degrees: one direction */
#define FIT_RESIDUAL 2e-3

typedef struct Watch {
    u32 addr;
    char type[4];
} Watch;
typedef struct Draw {
    u32 first, n;
} Draw;
typedef struct Pool {
    double m[4][4], f[3], e[3];
    u32 draws, samples, solved; /* solved: the matrix is determined (the samples are not all on one plane) */
    u32 list[DRAW_MAX];
} Pool;

int pace_rec_on;
static FILE *s_file;
static Watch s_watch[WATCH_MAX];
static u32 s_nwatch, s_ndraw, s_nsamp, s_seen, s_rows, s_npool;
static Draw s_draw[DRAW_MAX];
static float s_pos[SAMPLE_MAX][3], s_clip[SAMPLE_MAX][4], s_tpos[SAMPLE_MAX][3], s_tclip[SAMPLE_MAX][4];
static Pool s_pool[POOL_MAX];
static PaceRead s_read;

void pace_rec_reader(PaceRead fn) { s_read = fn; }

static void watches(const char *list)
{
    for (const char *p = list; *p && s_nwatch < WATCH_MAX;) {
        char *end;
        Watch w = {(u32)strtoul(p, &end, 16), "u32"};
        if (*end == ':') {
            size_t n = strcspn(end + 1, ",");
            if (n && n < sizeof w.type) memcpy(w.type, end + 1, n), w.type[n] = 0;
            end += 1 + n;
        }
        s_watch[s_nwatch++] = w;
        p = *end == ',' ? end + 1 : end;
    }
}

int pace_rec_option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!strcmp(arg, "--pace-watch")) {
        watches(value);
        return 2;
    }
    if (strcmp(arg, "--pace-record")) return 0;
    if (fopen_s(&s_file, value, "w") || !s_file) {
        port_log("pace: cannot write %s\n", value);
        return 2;
    }
    pace_rec_on = 1;
    return 2;
}

/* a[4][4] x = b[4][4] (four right-hand sides at once), partial pivoting; 0 if singular */
static int solve(double a[4][4], double b[4][4])
{
    for (int c = 0; c < 4; c++) {
        int piv = c;
        for (int r = c + 1; r < 4; r++)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-12) return 0;
        for (int k = 0; k < 4; k++) {
            double t = a[c][k]; a[c][k] = a[piv][k], a[piv][k] = t;
            t = b[c][k]; b[c][k] = b[piv][k], b[piv][k] = t;
        }
        for (int r = 0; r < 4; r++) {
            if (r == c) continue;
            double f = a[r][c] / a[c][c];
            for (int k = 0; k < 4; k++) a[r][k] -= f * a[c][k], b[r][k] -= f * b[c][k];
        }
    }
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) b[r][k] /= a[r][r];
    return 1;
}

static double det3(const double m[3][3])
{
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

/* m[row][col]: clip_col = sum_row [x y z 1]_row m[row][col]. Positions are centred and scaled first. */
static double residual(const float (*p)[3], const float (*c)[4], u32 n, const double m[4][4])
{
    double err = 0, mag = 0;
    for (u32 i = 0; i < n; i++)
        for (int k = 0; k < 4; k++) {
            double v = m[3][k];
            for (int r = 0; r < 3; r++) v += p[i][r] * m[r][k];
            err += (v - c[i][k]) * (v - c[i][k]), mag += (double)c[i][k] * c[i][k];
        }
    return mag > 0 ? sqrt(err / mag) : 1.0;
}

/* m[row][col]: clip_col = sum_row [x y z 1]_row m[row][col]. Positions are centred and scaled first, and a small
 * ridge keeps a flat set solvable for its residual. 0: no single matrix; 1: one matrix fits but a flat set leaves it
 * undetermined; 2: fitted and determined. */
static int fit(const float (*p)[3], const float (*c)[4], u32 n, double m[4][4])
{
    double mu[3] = {0}, sc = 0, a[4][4] = {{0}}, g[4][4] = {{0}}, cov[3][3];
    if (n < 5u) return 0;
    for (u32 i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) mu[k] += p[i][k] / n;
    for (u32 i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) sc += (p[i][k] - mu[k]) * (p[i][k] - mu[k]);
    if (!(sc > 0) || !isfinite(sc)) return 0;
    sc = sqrt(sc / n);
    for (u32 i = 0; i < n; i++) {
        double q[4] = {(p[i][0] - mu[0]) / sc, (p[i][1] - mu[1]) / sc, (p[i][2] - mu[2]) / sc, 1.0};
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 4; k++) a[r][k] += q[r] * q[k] / n, g[r][k] += q[r] * c[i][k] / n;
    }
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) cov[r][k] = a[r][k];
    int solved = det3(cov) >= 1e-4;
    for (int k = 0; k < 3; k++) a[k][k] += 1e-9;
    if (!solve(a, g)) return 0;
    for (int k = 0; k < 4; k++) {
        double t = g[3][k];
        for (int r = 0; r < 3; r++) m[r][k] = g[r][k] / sc, t -= g[r][k] * mu[r] / sc;
        m[3][k] = t;
    }
    return residual(p, c, n, m) < FIT_RESIDUAL ? 1 + solved : 0;
}

double pace_rec_residual(const float (*pos)[3], const float (*clip)[4], u32 n)
{
    double m[4][4];
    return fit(pos, clip, n, m) ? residual(pos, clip, n, m) : 1.0;
}

void pace_rec_draw(const float (*pos)[3], const float (*clip)[4], u32 n)
{
    s_seen++;
    if (!pace_rec_on || n < 5u || s_ndraw >= DRAW_MAX || s_nsamp + n > SAMPLE_MAX) return;
    memcpy(s_pos[s_nsamp], pos, n * sizeof s_pos[0]);
    memcpy(s_clip[s_nsamp], clip, n * sizeof s_clip[0]);
    s_draw[s_ndraw++] = (Draw){s_nsamp, n};
    s_nsamp += n;
}

static u32 gather(const Pool *o, const Draw *extra) /* the pool's samples (and one more draw's) into s_tpos/s_tclip */
{
    u32 n = 0;
    for (u32 i = 0; i <= o->draws; i++) {
        const Draw *d = i < o->draws ? &s_draw[o->list[i]] : extra;
        if (!d) break;
        memcpy(s_tpos[n], s_pos[d->first], d->n * sizeof s_pos[0]);
        memcpy(s_tclip[n], s_clip[d->first], d->n * sizeof s_clip[0]);
        n += d->n;
    }
    return n;
}

static int join(Pool *o, u32 di) /* 1 if draw di joins pool o */
{
    const Draw *d = &s_draw[di];
    double m[4][4];
    int r;
    if (o->solved && o->samples >= POOL_REFIT) {
        if (residual(&s_pos[d->first], &s_clip[d->first], d->n, o->m) >= FIT_RESIDUAL) return 0;
        r = 2;
    } else {
        if (!(r = fit(s_tpos, s_tclip, gather(o, d), m))) return 0;
        memcpy(o->m, m, sizeof m);
    }
    o->solved = r == 2, o->list[o->draws++] = di, o->samples += d->n;
    return 1;
}

static int camera(Pool *o) /* the view direction and the eye of a solved pool; 0 if it has no perspective */
{
    double (*m)[4] = o->m, f[3] = {m[0][3], m[1][3], m[2][3]}, t[3][3], u[3][3];
    double len = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), rhs[3] = {-m[3][0], -m[3][1], -m[3][3]};
    if (!o->solved || !(len > 1e-9 * (fabs(m[3][3]) + 1.0))) return 0; /* screen space or orthographic */
    for (int r = 0; r < 3; r++) t[0][r] = m[r][0], t[1][r] = m[r][1], t[2][r] = m[r][3]; /* the x, y, w columns */
    double dt = det3(t);
    if (fabs(dt) < 1e-20) return 0;
    for (int k = 0; k < 3; k++) {
        memcpy(u, t, sizeof u);
        for (int r = 0; r < 3; r++) u[r][k] = rhs[r];
        o->e[k] = det3(u) / dt, o->f[k] = f[k] / len;
    }
    return 1;
}

static void pool_frame(void)
{
    s_npool = 0;
    for (u32 i = 0; i < s_ndraw; i++) {
        u32 k = 0;
        while (k < s_npool && !join(&s_pool[k], i)) k++;
        if (k < s_npool || s_npool >= POOL_MAX) continue;
        Pool *o = &s_pool[s_npool];
        o->draws = o->samples = o->solved = 0;
        if (join(o, i)) s_npool++;
    }
}

static void header(void)
{
    fprintf(s_file, "tick,vblank,clock_ms");
    for (u32 i = 0; i < s_nwatch; i++) fprintf(s_file, ",w%08x_%s", s_watch[i].addr, s_watch[i].type);
    fprintf(s_file, ",draws,fitted,group,group_verts,fx,fy,fz,ex,ey,ez,vfx,vfy,vfz");
    for (u32 g = 1; g < GROUPS; g++) fprintf(s_file, ",a%u_n,a%u_fx,a%u_fy,a%u_fz,a%u_ex,a%u_ey,a%u_ez", g, g, g, g, g, g, g);
    fputc('\n', s_file);
}

static double watch_value(const Watch *w)
{
    union { double d; float f; u32 u; s32 s; u16 h; u8 b; u8 raw[8]; } v = {0};
    u32 size = !strcmp(w->type, "f64") ? 8u : !strcmp(w->type, "u16") ? 2u : !strcmp(w->type, "u8") ? 1u : 4u;
    if (!s_read || !s_read(w->addr, v.raw, size)) return NAN;
    if (!strcmp(w->type, "f64")) return v.d;
    if (!strcmp(w->type, "f32")) return v.f;
    if (!strcmp(w->type, "s32")) return v.s;
    return size == 2u ? v.h : size == 1u ? v.b : v.u;
}


static u32 take_group(const u32 *ok, u32 *used, double f[3], double e[3], u32 *draws)
{
    u32 best = 0, best_n = 0, big = 0;
    for (u32 i = 0; i < s_npool; i++) { /* the direction most of the remaining samples share */
        u32 n = 0;
        for (u32 j = 0; ok[i] && !used[i] && j < s_npool; j++) {
            const double *a = s_pool[i].f, *b = s_pool[j].f;
            if (ok[j] && !used[j] && a[0] * b[0] + a[1] * b[1] + a[2] * b[2] > SAME_DIR) n += s_pool[j].samples;
        }
        if (n > best_n) best_n = n, best = i;
    }
    memset(f, 0, 3 * sizeof *f), memset(e, 0, 3 * sizeof *e), *draws = 0;
    if (!best_n) return 0;
    double fb[3] = {s_pool[best].f[0], s_pool[best].f[1], s_pool[best].f[2]};
    for (u32 j = 0; j < s_npool; j++) {
        const double *b = s_pool[j].f;
        if (!ok[j] || used[j] || fb[0] * b[0] + fb[1] * b[1] + fb[2] * b[2] <= SAME_DIR) continue;
        used[j] = 1, *draws += s_pool[j].draws;
        for (int k = 0; k < 3; k++) f[k] += b[k] * s_pool[j].samples;
        if (s_pool[j].samples > big) big = s_pool[j].samples, memcpy(e, s_pool[j].e, 3 * sizeof *e);
    }
    double len = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (int k = 0; k < 3; k++) f[k] /= len;
    return best_n;
}

void pace_rec_frame(u32 tick, u32 vblank, double clock_ms, const float view_fwd[3])
{
    u32 fitted = 0, ok[POOL_MAX] = {0}, used[POOL_MAX] = {0}, n[GROUPS], draws[GROUPS];
    double f[GROUPS][3], e[GROUPS][3];
    if (!pace_rec_on) return;
    if (!s_rows++) header();
    pool_frame();
    for (u32 i = 0; i < s_npool; i++)
        if ((ok[i] = camera(&s_pool[i])) != 0) fitted += s_pool[i].draws;
    for (u32 g = 0; g < GROUPS; g++) n[g] = take_group(ok, used, f[g], e[g], &draws[g]);
    fprintf(s_file, "%u,%u,%.4f", tick, vblank, clock_ms);
    for (u32 i = 0; i < s_nwatch; i++) fprintf(s_file, ",%.9g", watch_value(&s_watch[i]));
    fprintf(s_file, ",%u,%u,%u,%u,%.7f,%.7f,%.7f,%.5g,%.5g,%.5g,%.6f,%.6f,%.6f", s_seen, fitted, draws[0], n[0], f[0][0], f[0][1],
            f[0][2], e[0][0], e[0][1], e[0][2], view_fwd[0], view_fwd[1], view_fwd[2]);
    for (u32 g = 1; g < GROUPS; g++)
        fprintf(s_file, ",%u,%.7f,%.7f,%.7f,%.5g,%.5g,%.5g", n[g], f[g][0], f[g][1], f[g][2], e[g][0], e[g][1], e[g][2]);
    fputc('\n', s_file);
    fflush(s_file);
    s_ndraw = s_nsamp = s_seen = 0;
}
