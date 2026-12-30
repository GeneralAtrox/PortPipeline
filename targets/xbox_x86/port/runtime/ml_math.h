/* The arithmetic under the recognised stretches (xbp_nm.h): a routine the recogniser has matched in a game's
 * translated code. Portable C; what differs between consoles is the
 * exactness profile, the rule that makes the native answer bit-identical to the original hardware.
 *
 * Profiles (ML_*): only ML_X87_PC53 is written. The others are what a console would add, not code yet.
 *   ML_X87_PC53  original Xbox, x87 with precision control 53 bits, round to nearest, every exception masked. A product
 *                of two binary32 values is exact in binary64 (24 + 24 bits), and every product of two normal binary32
 *                values lies far inside binary64's normal range, so each x87 add, rounded to 53 bits with its wider
 *                exponent, is exactly the binary64 add in the same order. The store to binary32 is one rounding of
 *                that binary64 value. The caller must refuse what the model leaves out: a denormal, infinite or NaN
 *                input (the x87 flags or propagates them its own way) and a result outside binary32's normal range
 *                (|z| < 2^-126 or >= 2^127: the x87's store takes its own path there).
 *   ML_SH4_FIPR  Dreamcast fipr/ftrv: the hardware's inexact inner product (wider internal sum, its own rounding);
 *                needs a bit model measured on hardware or the answer key, not IEEE order.
 *   ML_PPC_FMADDS GameCube / Xbox 360: fused multiply-add per term in binary64 then round to binary32 (fmadds), or
 *                the VMX dot product (vmaddfp, non-IEEE denormal flush) for Xbox 360 vector code.
 *
 * Every routine takes an order: the order in which the original adds its terms. Floating-point addition is not
 * associative, so the order is part of the routine's identity, recorded by the recogniser from the original code. */
/* The recogniser's kernel only: it keeps each sum wide and any order per element, which a stretch in the middle of a
 * function needs. Whole routines, shared by every console, are port/base/port_math.h's (docs/MATHS_LIBRARY.md). This
 * one keeps its own arithmetic because its proof (a check build and a replay) was taken on this text. */
#ifndef ML_MATH_H
#define ML_MATH_H
#include <math.h>
#include <string.h>

enum { ML_X87_PC53 = 1 };
enum { ML_ROWROW, ML_ROWCOL }; /* out[i][j] = sum_k a[i][k] * s[j][k] (row by row) or a[i][k] * s[k][j] (row by column) */

typedef struct MlMat4 {
    double a[16], s[16]; /* the inputs, widened (exact) */
    double z[16];        /* each element's sum, in the original's order, as the profile rounds it */
    float f[16];         /* each element stored to binary32 */
    unsigned inexact;    /* some add or store rounded (the x87's PE) */
    unsigned refused;    /* an input or result the profile's model does not cover: the caller runs the original */
} MlMat4;

/* A binary32 the PC53 model takes as it is: zero or normal. */
static __inline int ml_f32_plain(unsigned bits)
{
    unsigned e = (bits >> 23) & 255u;
    return e - 1u < 254u || !(bits << 1);
}

/* 4x4 binary32 matrix product under ML_X87_PC53. ord[n][t]: the k of the t-th term added for element n = 4 i + j, so
 * z = ((p[ord0] + p[ord1]) + p[ord2]) + p[ord3]. want_pe: also say whether anything rounded (TwoSum and the store
 * check); a caller whose sticky flag is already set skips that work. */
static __inline void ml_mat4_mul_pc53(MlMat4 *m, const unsigned *abits, const unsigned *sbits, int form,
                                      const unsigned char ord[16][4], int want_pe)
{
    unsigned bad = 0, pe = 0;
    for (int n = 0; n < 16; n++) {
        float fa, fs;
        bad |= !ml_f32_plain(abits[n]) || !ml_f32_plain(sbits[n]);
        memcpy(&fa, &abits[n], 4), memcpy(&fs, &sbits[n], 4);
        m->a[n] = fa, m->s[n] = fs;
    }
    for (int n = 0; n < 16; n++) {
        int i = n >> 2, j = n & 3;
        const unsigned char *o = ord[n];
        double p[4];
        for (int t = 0; t < 4; t++) {
            int k = o[t];
            p[t] = m->a[4 * i + k] * m->s[form == ML_ROWROW ? 4 * j + k : 4 * k + j];
        }
        double z = p[0] + p[1];
        if (want_pe) pe |= (p[0] - (z - (z - p[0]))) + (p[1] - (z - p[0])) != 0;
        double y = z + p[2];
        if (want_pe) pe |= (z - (y - (y - z))) + (p[2] - (y - z)) != 0;
        z = y + p[3];
        if (want_pe) pe |= (y - (z - (z - y))) + (p[3] - (z - y)) != 0;
        double mag = fabs(z);
        bad |= z != 0 && !(mag >= 0x1p-126 && mag < 0x1p127);
        m->z[n] = z;
        m->f[n] = (float)z;
        if (want_pe) pe |= (double)m->f[n] != z;
    }
    m->inexact = pe;
    m->refused = bad;
}

/* The x87's C1 after storing element n: set when the store rounded the magnitude up. */
static __inline unsigned ml_store_up(const MlMat4 *m, int n)
{
    return fabs((double)m->f[n]) > fabs(m->z[n]);
}
#endif
