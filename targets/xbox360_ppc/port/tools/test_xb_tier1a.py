"""Offscreen tests for Xbox 360 simulation, pacing and audio clocks.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_xb_wave17 import PORT, RT

BASE = PORT.parents[2] / "port/base"


@unittest.skipUnless(shutil.which("cl"), "requires VS x64")
class Tier1A(unittest.TestCase):
    def test_live_and_rate(self):
        code = HEAD + TEST
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "scanout.c").write_text(code)
            for cc in ("cl", "clang-cl"):
                if not shutil.which(cc):
                    continue
                flags = ["/external:anglebrackets", "/external:W0"] if cc == "cl" else []
                subprocess.run([cc, "/nologo", "/O2", "/W4", "/WX", "/fp:strict", "/DTC_PORT",
                                "/DWIN32_LEAN_AND_MEAN", *flags, f"/I{BASE}", f"/I{RT}",
                                f"/I{PORT.parent / 'runtime'}", "scanout.c", "d3d11.lib"], cwd=root, check=True)
                subprocess.run([root / "scanout.exe"], cwd=root, check=True)


HEAD = r"""
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <stdarg.h>
#include "present.h"
#include "xb.h"
#include "xb_rate.h"
const PortConsole port_console = {.tick_hz = 60};
"""

TEST = r"""
static void rates(void)
{
    const unsigned rates[] = {30,50,60,120,144};
    for (int i = 0; i < 5; ++i) {
        unsigned hz = port_rates.sim_hz = rates[i], c[6] = {0};
        u64 q = 0, us = 0, virt = 0, a = 0, b = 0, cb = 0;
        for (u64 k = 1; k <= 14400; ++k) {
            q += xb_period(10000003, hz, c);
            us += xb_period(1000000, hz, c+1);
            virt += xb_period(VIRT_HZ, hz, c+2);
            a += xb_tick_samples(44100, c+3);
            b += xb_tick_samples(48000, c+4);
            cb += xb_period(10000003ull * 256, 48000, c+5);
            assert(q == k*10000003/hz && us == k*1000000/hz && virt == k*VIRT_HZ/hz);
            assert(a == k*44100/hz && b == k*48000/hz && cb == k*10000003*256/48000);
        }
    }
}
int main(void)
{
    rates();
    puts("PASS five rates and fractional sample carry");
    return 0;
}
"""
