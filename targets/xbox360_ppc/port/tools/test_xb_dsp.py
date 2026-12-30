"""Compare the native block helpers with independent byte and scalar references."""
import shutil
import tempfile
import unittest
from pathlib import Path

from test_xb_leaf_abi import run_c

PROGRAM = r"""
#include "xb_dsp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
static u8 arena[8192];
u8 *tc_base = arena;
#define CHECK(x) do { if (!(x)) { printf("line %d\n", __LINE__); return 1; } } while (0)

static int gather(int stereo)
{
    const u64 steps[] = {0, 0x100000000ull, 0xb5dc3000ull, 0x21e003333ull};
    for (int trial = 0; trial < 512; trial++) {
        u64 src = 0x100000100ull + (u32)(trial & 15);
        u64 step = steps[trial % 4], phase = (u64)(u32)trial * 0x1f153a9bull;
        u64 ref = phase, last = 0;
        u32 out[4][4] = {0}, expected[4][4] = {0};
        for (int i = 0; i < 8; ++i) {
            last = src + (u32)((ref >> 32) * (stereo ? 4u : 2u));
            ref += step;
            for (int ch = 0; ch < (stereo ? 4 : 2); ++ch) {
                u32 p = (u32)last + (u32)ch * 2u;
                u32 sample = (u32)arena[p] * 256u + (((p + 1) % 16) ? arena[p + 1] : 0u);
                u32 *slot = &expected[ch][i/2];
                *slot = (*slot << 16) | sample;
            }
        }
        u64 pos = xb_src_block(src, &phase, step, stereo, out[0], out[stereo ? 2 : 1],
                               stereo ? out[1] : NULL, stereo ? out[3] : NULL);
        CHECK(ref == phase && pos == last && !memcmp(expected, out, sizeof out));
    }
    return 0;
}

static int router(int mix)
{
    u32 gain[4], step[4];
    float ref[4] = {0.125f, -0.25f, 1.0f, -0.0f};
    float delta[4] = {0.00123f, 0.007f, -0.0001f, -0.0f};
    memcpy(gain, ref, sizeof gain);
    memcpy(step, delta, sizeof step);
    u32 expected[256];
    for (u32 i = 0; i < 256; ++i) {
        float x = (float)((int)i - 128) * 0.00732f;
        float y = (float)i * 0.00031f;
        wrf32(4*i, x);
        wrf32(1024+4*i, y);
        float z = i >= 252 ? y : mix ? fmaf(x, ref[i%4], y) : x * ref[i%4];
        if (i < 252) ref[i%4] += delta[i%4];
        memcpy(expected+i, &z, 4);
    }
    CHECK(xb_router_prefix(0, 1024, 4096, gain, step, mix) == 63);
    CHECK(!memcmp(gain, ref, sizeof gain));
    for (u32 i = 0; i < 4; ++i) CHECK(rd32(4096 + 4*i) == gain[i]);
    for (u32 i = 0; i < 256; ++i) CHECK(rd32(1024 + 4*i) == expected[i]);
    /* Refuse the first exceptional vector before touching either output. */
    wr32(32, 0x7fc12345u);
    u32 before = rd32(1056);
    CHECK(xb_router_prefix(0, 1024, 4096, gain, step, mix) == 2);
    CHECK(rd32(1056) == before);
    xb_vmx_mode = 2;
    CHECK(!xb_router_prefix(0, 1024, 4096, gain, step, mix));
    xb_vmx_mode = 0;
    return 0;
}

int main(void)
{
    for (u32 i = 0; i < sizeof arena; ++i) arena[i] = (u8)(i * 139u + i / 19u);
    CHECK(!gather(0) && !gather(1));
    CHECK(!router(0));
    if (xs_fma_ok()) CHECK(!router(1));
    printf("SRC and router passed, FMA=%d\n", xs_fma_ok());
    return 0;
}
"""


class Dsp(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
    def test_kernels(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "dsp.c"
            p.write_text(PROGRAM)
            run_c(p.parent, [p], simd=True)


if __name__ == "__main__":
    unittest.main()
