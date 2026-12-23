/* The widescreen check's image detectors (wide_check.h), on the finished frame read back at present: the seam at
 * each old 4:3 edge, and with --wide-check-unfilled the sentinel left in the side strips. Console-independent: they
 * see only pixels. Nearest existing: present_edges.c gfx_bars_lit (counts lit pixels on a grid in the bars).
 *
 * The seam. At an old edge, the step from the two columns just outside to the two just inside, per row and channel.
 * A row votes when its step is at least SEAM_T levels (of 255) and at least SEAM_R times the step measured SEAM_K
 * columns further in and further out (the picture's own texture there). An overlay left at 4:3 makes most rows vote
 * with one sign, the same inside-minus-outside sign at both edges; a real scene does not line its edges up on those
 * two columns. The frame's score is the smaller of the two edges' voting shares when their signs agree (else 0), and
 * a score of SEAM_F or more is a finding: kind=edge-to-black when the outside columns are near black at both edges
 * (a 4:3 picture with empty sides, as a pillarboxed title screen), else kind=tint. The thresholds come from
 * measurement (REPORT.md): with --wide-check-calibrate every frame's shares at the real edges and at decoy column
 * pairs go to seam_calib.csv. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wide_check.h"

#define SEAM_K 4
#define SEAM_R 2.0f
static const f32 SEAM_T = 6.0f, SEAM_F = 0.5f, SEAM_BLACK = 16.0f;
static const f32 k_calib_t[4] = {3.0f, 6.0f, 10.0f, 16.0f};
static const f32 k_decoy[8] = {-0.07f, -0.05f, -0.035f, -0.02f, 0.02f, 0.035f, 0.05f, 0.07f};
static FILE *g_calib;

typedef struct Seam {
    f32 share; /* the larger of the two signs' voting shares, best channel */
    int sign;  /* inside minus outside: +1 or -1 */
    int channel;
    f32 step;  /* the mean step of the voting rows */
} Seam;

static f32 at(const u8 *row, int c, int i) { return (f32)row[i * 4 + c]; }

/* The step at column b (inside starts at b, going dir) on one row: inside pair minus outside pair. */
static f32 step(const u8 *row, int c, int b, int dir)
{
    return 0.5f * (at(row, c, b) + at(row, c, b + dir)) - 0.5f * (at(row, c, b - dir) + at(row, c, b - 2 * dir));
}

/* One edge: inside begins at column b and runs dir (+1 left edge, -1 right edge), rows a0..a1. */
static Seam seam_edge(const u8 *px, u32 stride, u32 w, int b, int dir, u32 a0, u32 a1, f32 t)
{
    Seam best = {0, 1, 0, 0};
    int lo = b - (SEAM_K + 3), hi = b + (SEAM_K + 3);
    if (lo < 0 || hi >= (int)w || a1 <= a0) return best;
    for (int c = 0; c < 3; c++) {
        u32 pos = 0, neg = 0;
        f32 sum_pos = 0, sum_neg = 0;
        for (u32 y = a0; y < a1; y++) {
            const u8 *row = px + (size_t)y * stride;
            f32 d = step(row, c, b, dir), c1 = step(row, c, b + SEAM_K * dir, dir);
            f32 c2 = step(row, c, b - SEAM_K * dir, dir);
            if (fabsf(d) < t || fabsf(d) < SEAM_R * fmaxf(fabsf(c1), fabsf(c2))) continue;
            if (d > 0) pos++, sum_pos += d;
            else neg++, sum_neg += d;
        }
        f32 n = (f32)(a1 - a0), share = (f32)(pos > neg ? pos : neg) / n;
        if (share > best.share) {
            best.share = share, best.sign = pos >= neg ? 1 : -1, best.channel = c;
            best.step = pos >= neg ? sum_pos / (f32)(pos ? pos : 1) : sum_neg / (f32)(neg ? neg : 1);
        }
    }
    return best;
}

/* The mean level of the two columns just outside an edge, rows a0..a1, all channels. */
static f32 outside(const u8 *px, u32 stride, int b, int dir, u32 a0, u32 a1)
{
    f32 sum = 0;
    for (u32 y = a0; y < a1; y++) {
        const u8 *row = px + (size_t)y * stride;
        for (int c = 0; c < 3; c++) sum += at(row, c, b - dir) + at(row, c, b - 2 * dir);
    }
    return a1 > a0 ? sum / (f32)(6u * (a1 - a0)) : 0.0f;
}

static f32 score(const Seam *l, const Seam *r) { return l->sign == r->sign ? fminf(l->share, r->share) : 0.0f; }

static void calibrate(const u8 *px, u32 stride, u32 w, const u32 scr[4], u32 frame)
{
    char path[512];
    if (!g_calib) {
        snprintf(path, sizeof path, "%s/seam_calib.csv", wide_check_dir());
        if (fopen_s(&g_calib, path, "w")) g_calib = NULL;
        if (!g_calib) return;
        fprintf(g_calib, "frame,offset,t,left,left_sign,right,right_sign,score\n");
    }
    for (int k = -1; k < 8; k++) {
        int off = k < 0 ? 0 : (int)lroundf(k_decoy[k] * (f32)w);
        for (int ti = 0; ti < 4; ti++) {
            Seam l = seam_edge(px, stride, w, (int)scr[0] + off, 1, scr[1], scr[1] + scr[3], k_calib_t[ti]);
            Seam r = seam_edge(px, stride, w, (int)(scr[0] + scr[2]) - 1 - off, -1, scr[1], scr[1] + scr[3],
                               k_calib_t[ti]);
            fprintf(g_calib, "%u,%d,%g,%.4f,%d,%.4f,%d,%.4f\n", frame, off, (double)k_calib_t[ti], (double)l.share,
                    l.sign, (double)r.share, r.sign, (double)score(&l, &r));
        }
    }
    fflush(g_calib);
}

static void unfilled(const u8 *px, u32 stride, u32 w, u32 h, const u32 scr[4])
{
    u32 left = 0, right = 0, x, y, side = scr[0], right_w = w - scr[0] - scr[2];
    for (y = 0; y < h; y++) {
        const u8 *row = px + (size_t)y * stride;
        for (x = 0; x < w; x++) {
            if (x == scr[0]) x = scr[0] + scr[2];
            if (x >= w) break;
            const u8 *p = row + x * 4u;
            if (p[0] >= 240 && p[1] <= 16 && p[2] >= 240) {
                if (x < scr[0]) left++;
                else right++;
            }
        }
    }
    f32 lf = side ? (f32)left / (f32)(side * h) : 0, rf = right_w ? (f32)right / (f32)(right_w * h) : 0;
    if (lf < 0.002f && rf < 0.002f) return;
    WideFinding f = {"unfilled", 0, "", {-1, -1, 1, 1}};
    u32 sides = (lf >= 0.002f ? 1u : 0u) | (rf >= 0.002f ? 2u : 0u);
    f.id = wide_check_hash(&sides, sizeof sides, 0x756e66696c6cull);
    snprintf(f.text, sizeof f.text, "left=%.1f%% right=%.1f%% (sentinel pixels in the side strips)", (double)(lf * 100),
             (double)(rf * 100));
    wide_check_report(&f);
}

void wide_check_image(const u8 *px, u32 stride, u32 w, u32 h, const u32 scr[4], u32 frame)
{
    static const char names[] = "RGB";
    if (scr[2] >= w || scr[0] < SEAM_K + 4u) return; /* no side strips (a 4:3 or taller frame): nothing to see */
    if (wide_check_calibrating()) calibrate(px, stride, w, scr, frame);
    if (g_wide_unfill) { /* the sentinel makes a step at every unfilled edge: the seam has nothing to say */
        unfilled(px, stride, w, h, scr);
        return;
    }
    Seam l = seam_edge(px, stride, w, (int)scr[0], 1, scr[1], scr[1] + scr[3], SEAM_T);
    Seam r = seam_edge(px, stride, w, (int)(scr[0] + scr[2]) - 1, -1, scr[1], scr[1] + scr[3], SEAM_T);
    if (score(&l, &r) < SEAM_F) return;
    f32 lo = outside(px, stride, (int)scr[0], 1, scr[1], scr[1] + scr[3]);
    f32 ro = outside(px, stride, (int)(scr[0] + scr[2]) - 1, -1, scr[1], scr[1] + scr[3]);
    u32 black = lo < SEAM_BLACK && ro < SEAM_BLACK;
    WideFinding f = {"seam", 0, "", {-1, -1, 1, 1}};
    u32 key[3] = {(u32)l.sign, (u32)l.channel, black};
    f.id = wide_check_hash(key, sizeof key, 0x7365616dull);
    snprintf(f.text, sizeof f.text,
             "kind=%s left=%.2f right=%.2f sign=%c channel=%c step=%.1f/%.1f (inside minus outside) outside=%.0f/%.0f",
             black ? "edge-to-black" : "tint", (double)l.share, (double)r.share, l.sign > 0 ? '+' : '-',
             names[l.channel], (double)l.step, (double)r.step, (double)lo, (double)ro);
    wide_check_report(&f);
}
