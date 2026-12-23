/* The shared maths library's routines (port_math.h). Every console kit builds port/base/*.c, so this file needs no
 * build change to be there; a routine no adapter calls costs nothing at run time. */
#include <math.h>
#include <string.h>
#include "port_math.h"

/* A fused multiply-add rounds once where the originals round twice. The kits build with strict floating point, which
 * already forbids it; this keeps the file right in a build that does not. */
#if defined(_MSC_VER) && !defined(__clang__)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#define F32_MIN_NORMAL 0x1p-126
#define F32_SAFE_LIMIT 0x1p127 /* below the largest binary32, so no store under it can round to infinity */

typedef struct Track {
    int want_inexact, inexact, refused;
} Track;

/* Zero or normal. Tested on the bits, so that no flag or signal depends on it. */
static int plain(float f)
{
    unsigned bits;
    memcpy(&bits, &f, sizeof bits);
    return ((bits >> 23) & 255u) - 1u < 254u || !(bits << 1);
}

static int all_plain(const float *f, int n)
{
    int ok = 1;
    for (int i = 0; i < n; i++) ok &= plain(f[i]);
    return ok;
}

/* a + b rounded to binary64. The two bracketed halves add up to its exact error (Knuth's two-sum). */
static double add(double a, double b, Track *t)
{
    double z = a + b;
    if (t->want_inexact) {
        double bb = z - a;
        t->inexact |= (a - (z - bb)) + (b - bb) != 0;
    }
    return z;
}

/* z stored to binary32. */
static float store(double z, Track *t)
{
    double size = fabs(z);
    float f = (float)z;
    t->refused |= !(size >= F32_MIN_NORMAL && size < F32_SAFE_LIMIT) && z != 0;
    t->inexact |= t->want_inexact && (double)f != z;
    return f;
}

static Track begin(PortMathStatus *status)
{
    Track t = {0, 0, 0};
    if (status) t.want_inexact = status->want_inexact;
    return t;
}

static void finish(PortMathStatus *status, const Track *t, double last, float stored)
{
    if (!status) return;
    status->inexact = t->inexact;
    status->rounded_up = fabs((double)stored) > fabs(last);
}

int port_mat4_mul(float *out, const float *a, const float *b, PortSum4 sum, PortMathStatus *status)
{
    Track t = begin(status);
    double x[16], y[16], z = 0;
    float r[16];
    if (!all_plain(a, 16) || !all_plain(b, 16)) return PORT_MATH_REFUSED;
    for (int n = 0; n < 16; n++) x[n] = a[n], y[n] = b[n];
    for (int n = 0; n < 16; n++) {
        const double *row = x + (n & 12), *col = y + (n & 3);
        double p0 = row[0] * col[0], p1 = row[1] * col[4], p2 = row[2] * col[8], p3 = row[3] * col[12];
        if (sum == PORT_SUM4_PAIRS) {
            double even = add(p0, p2, &t), odd = add(p1, p3, &t);
            z = add(even, odd, &t);
        } else {
            z = add(p0, p1, &t);
            z = add(z, p2, &t);
            z = add(z, p3, &t);
        }
        r[n] = store(z, &t);
    }
    if (t.refused) return PORT_MATH_REFUSED;
    memcpy(out, r, sizeof r);
    finish(status, &t, z, r[15]);
    return PORT_MATH_OK;
}

int port_mat4_from_quat(float *out, const float *q, PortQuatTerms *terms, PortMathStatus *status)
{
    Track t = begin(status);
    PortQuatTerms v;
    float r[16] = {0};
    if (!all_plain(q, 4)) return PORT_MATH_REFUSED;
    double x = q[0], y = q[1], z = q[2], w = q[3];
    double x2 = store(2.0 * x, &t), y2 = store(2.0 * y, &t), z2 = 2.0 * z;
    double wx = x2 * w, wy = y2 * w, wz = z2 * w, zz = z2 * z; /* never stored: exact */
    v.xx = store(x2 * x, &t);
    v.xy = store(y2 * x, &t);
    v.xz = store(z2 * x, &t);
    v.yy = store(y2 * y, &t);
    v.yz = store(z2 * y, &t);

    r[0] = store(add(add(1.0, -(double)v.yy, &t), -zz, &t), &t);
    r[1] = store(add(v.xy, wz, &t), &t);
    r[2] = store(add(v.xz, -wy, &t), &t);

    double one_less_xx = add(1.0, -(double)v.xx, &t);
    v.one_less_xx = store(one_less_xx, &t);
    r[4] = store(add(v.xy, -wz, &t), &t);
    r[5] = store(add(one_less_xx, -zz, &t), &t);
    r[6] = store(add(v.yz, wx, &t), &t);

    r[8] = store(add(v.xz, wy, &t), &t);
    r[9] = store(add(v.yz, -wx, &t), &t);
    r[10] = store(add(v.one_less_xx, -(double)v.yy, &t), &t);
    r[15] = 1.0f;

    if (t.refused) return PORT_MATH_REFUSED;
    memcpy(out, r, sizeof r);
    if (terms) *terms = v;
    finish(status, &t, 1.0, r[15]);
    return PORT_MATH_OK;
}

static void swap_rows(float m[4][4], int i, int j)
{
    float row[4];
    memcpy(row, m[i], sizeof row);
    memcpy(m[i], m[j], sizeof row);
    memcpy(m[j], row, sizeof row);
}

/* row = row * scale. */
static void scale_row(float *row, double scale, Track *t)
{
    for (int k = 0; k < 4; k++) row[k] = store(scale * row[k], t);
}

/* row = row - f * pivot. The first product stays wide; the other three are stored before they are subtracted. */
static void eliminate(float *row, const float *pivot, double f, Track *t)
{
    row[0] = store(row[0] - f * pivot[0], t);
    for (int k = 1; k < 4; k++) {
        double product = store(f * pivot[k], t);
        row[k] = store(row[k] - product, t);
    }
}

int port_mat4_inv(float *out, const float *m)
{
    static const float identity[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    Track t = {0, 0, 0};
    float a[4][4], inv[4][4];
    if (!all_plain(m, 16)) return PORT_MATH_REFUSED;
    memcpy(a, m, sizeof a);
    memcpy(inv, identity, sizeof inv);
    for (int i = 0; i < 4; i++) {
        int best = i;
        for (int r = i + 1; r < 4; r++)
            if (fabs((double)a[best][i]) < fabs((double)a[r][i])) best = r;
        if (best != i) swap_rows(a, i, best), swap_rows(inv, i, best);
        if (a[i][i] == 0) {
            memcpy(out, identity, sizeof identity);
            return PORT_MATH_SINGULAR;
        }
        double scale = 1.0 / a[i][i];
        scale_row(inv[i], scale, &t);
        scale_row(a[i], scale, &t);
        for (int r = 0; r < 4; r++) {
            if (r == i) continue;
            double f = a[r][i];
            eliminate(inv[r], inv[i], f, &t);
            eliminate(a[r], a[i], f, &t);
        }
        if (t.refused) return PORT_MATH_REFUSED;
    }
    memcpy(out, inv, sizeof inv);
    return PORT_MATH_OK;
}
