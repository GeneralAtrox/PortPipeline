/* The shared maths library: whole routines that games of every console contain (a 4x4 product, a rotation from a
 * quaternion, a 4x4 inverse), in plain C on host floats. The top of three tiers (docs/MATHS_LIBRARY.md):
 *   1. here: the arithmetic. It knows no guest memory, registers, byte order or game.
 *   2. a console's adapter (the original Xbox's is xbp_math.c): fetches the arguments as that console passes them,
 *      converts byte order, calls a routine here, and leaves the registers and memory the original leaves.
 *   3. a game's profile (game.json): which of the game's functions are answered by which routine.
 *
 * Exactness. A routine gives the original's bits, not merely a close answer, so where the original rounds and the
 * order it adds in are part of each routine. The model all of them use: every product of two binary32 values is held
 * exactly in binary64, every sum rounds once to binary64, and a value rounds to binary32 only where the original stores
 * it. That is the x87 with 53-bit precision control, and any FPU's double-precision operations on single operands. It
 * is not a fused multiply-add, nor single-precision arithmetic that rounds every operation to 24 bits, nor a dot
 * product done as one instruction (the SH-4's fipr and ftrv): those need routines of their own.
 *
 * What the model leaves out is refused, never approximated: an input that is denormal, infinite or NaN, and a stored
 * value outside binary32's normal range. A refusal writes nothing, so the caller can run the original instead.
 *
 * Matrices are 16 floats, row after row; a product is out[i][j] = sum over k of a[i][k] * b[k][j]. For column-major
 * matrices swap a and b. Every input is read before any output is written, so out may be, or overlap, an input. */
#ifndef PORT_MATH_H
#define PORT_MATH_H
#ifdef __cplusplus
extern "C" {
#endif

enum { PORT_MATH_REFUSED, PORT_MATH_OK, PORT_MATH_SINGULAR };

/* How a dot product adds its four terms p0..p3. Floating-point addition is not associative: this changes bits. */
typedef enum PortSum4 {
    PORT_SUM4_CHAIN, /* ((p0 + p1) + p2) + p3 */
    PORT_SUM4_PAIRS  /* (p0 + p2) + (p1 + p3) */
} PortSum4;

/* For an adapter that must also leave the FPU's status flags. Pass NULL when only the values matter. */
typedef struct PortMathStatus {
    int want_inexact; /* in: work out inexact (extra arithmetic; skip it when the guest's sticky flag is already set) */
    int inexact;      /* out: some sum or store rounded; 0 when not asked for */
    int rounded_up;   /* out: the last store rounded away from zero */
} PortMathStatus;

/* The rounded values port_mat4_from_quat forms on the way, for an adapter that must also leave the original's locals. */
typedef struct PortQuatTerms {
    float xx, xy, xz, yy, yz; /* 2 * x * x and so on */
    float one_less_xx;
} PortQuatTerms;

/* out = a * b. */
int port_mat4_mul(float *out, const float *a, const float *b, PortSum4 sum, PortMathStatus *status);

/* The rotation matrix of the quaternion q = (x, y, z, w), row-vector convention (Direct3D's). q is not normalised.
 * Not symmetric in its axes: 2z is never rounded, and [2][2] uses 1 - xx rounded where [1][1] uses it wide. */
int port_mat4_from_quat(float *out, const float *q, PortQuatTerms *terms, PortMathStatus *status);

/* The inverse by Gauss-Jordan elimination, taking the largest pivot in each column (the first of equal ones).
 * PORT_MATH_SINGULAR: a pivot was zero; out is then the identity. */
int port_mat4_inv(float *out, const float *m);

#ifdef __cplusplus
}
#endif
#endif
