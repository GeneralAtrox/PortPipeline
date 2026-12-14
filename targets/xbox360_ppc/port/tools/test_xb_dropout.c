/* cl /W4 /WX /O2 test_xb_dropout.c && test_xb_dropout.exe */
#include <assert.h>
#include <math.h>
#include <string.h>

#define XB_MIX_PARTIAL_RECOVERY 1
#include "../runtime/xb_dropout.h"

static void level(double *x)
{
    for (unsigned i = 0; i < 256; ++i) {
        x[2 * i] = 0.40;
        x[2 * i + 1] = -0.40;
    }
}

static void dip(double *x, unsigned first)
{
    x[2 * first] = 0.16;
    x[2 * (first + 1)] = 0.10;
    x[2 * (first + 2)] = 0.09;
    x[2 * (first + 3)] = 0.01;
    x[2 * (first + 4)] = 0.32;
}

int main(void)
{
    double x[512], expected[512];
    level(x);
    level(expected);
    dip(x, 221);
    assert(repair_dropouts(x, 256) == 5);
    assert(!memcmp(x, expected, sizeof x));

    /* A similar figure in a different part of the block is music. */
    dip(x, 145);
    memcpy(expected, x, sizeof x);
    assert(!repair_dropouts(x, 256));
    assert(!memcmp(x, expected, sizeof x));

    /* Leave a sustained change and a real zero crossing alone. */
    level(x);
    dip(x, 221);
    for (unsigned i = 226; i < 256; ++i) x[2 * i] = -0.4;
    for (unsigned i = 190; i < 256; ++i) x[2 * i + 1] = 0;
    memcpy(expected, x, sizeof x);
    assert(!repair_dropouts(x, 256));
    assert(!memcmp(x, expected, sizeof x));

    level(x);
    dip(x, 221);
    assert(!repair_dropouts(x, 224));

    /* A changing, correlated voice lost two source samples. */
    level(x);
    for (unsigned i = 190; i < 194; ++i) x[2 * i] = x[2 * i + 1] = 0.001;
    x[388] = -0.2;
    x[389] = 0.2;
    assert(repair_dropouts(x, 256) == 8);
    assert(fabs(x[380] - 0.28) < 1e-6 && fabs(x[387] - 0.08) < 1e-6);

    /* One channel alone is insufficient to bridge a zero crossing. */
    x[380] = x[382] = 0;
    x[384] = -0.3;
    assert(!repair_dropouts(x, 256));
    return 0;
}
