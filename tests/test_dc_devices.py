"""Exercise the kit call boundary with and without a compiled native table."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "port/tools"))
import game_config

SOURCES = ("port/runtime/tx/tx_rt.c", "port/runtime/dc_devices.c", "port/runtime/dc_hook.c",
           "port/runtime/dc_observe.c", "port/runtime/dc_native_c.c", "port/runtime/maple_bus.c",
           "port/sdk/kamui_ta.c", "port/sdk/sy_chain.c", "tests/test_dc_devices.c")
INCLUDES = ("port/runtime", "port/runtime/tx", "port/sdk", "port/pvr", "port/base",
            "targets/dreamcast_sh4/runtime_rd")


# Explicit hook registrations are negative controls only. As in test_dc_tier1a,
# create them in the temporary fixture, never in a shipped compilation unit.
OBSERVER = r'''
#include <stdlib.h>
#include "platform.h"
#include "dc_observe.h"
void mark(char c);
static void legacy(u32 target, void *arg)
{
    if (target != 0x8c000020u || !port_hook_args()) exit(98);
    mark(*(const char *)arg);
}
void test_observer(u32 pc, const char *label)
{
    port_hook_call(pc, legacy, legacy, (void *)label);
}
'''


def build(folder, native):
    (folder / "negative.c").write_text(OBSERVER)
    exe = folder / ("on.exe" if native else "off.exe")
    (folder / "port_config.h").write_text("#define PORT_IMAGE_BASE 0x8c010000u\n" +
                                          ("#define PORT_DC_NATIVE_C 1\n" if native else ""))
    flags = ["/nologo", "/DWIN32_LEAN_AND_MEAN", "/O2", "/W4", "/WX", "/Gy", "/utf-8", "/arch:SSE2", "/fp:strict", "/I.",
             *("/I" + str(ROOT / d) for d in INCLUDES), *(str(ROOT / f) for f in SOURCES),
             "negative.c", "/Fe" + exe.name, "/link", "/OPT:REF", "/WX"]
    cmd = subprocess.list2cmdline(flags)
    r = subprocess.run(f'cmd /d /s /c ""{game_config.vcvars32()}" >nul && cl {cmd}"',
                       cwd=folder, capture_output=True, text=True, timeout=300)
    if r.returncode:
        raise AssertionError(r.stdout + r.stderr)
    return exe


@unittest.skipUnless(game_config.vcvars32(), "requires MSVC x86")
class DeviceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.off, cls.on = [build(Path(tmp.name), mode) for mode in (False, True)]

    def test_caller_stack(self):
        for exe in (self.off, self.on):
            with self.subTest(exe=exe):
                result = subprocess.run([exe, "stack"], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_collision(self):
        for mode in ("wildcard", "collision", "mirror"):
            with self.subTest(mode=mode):
                result = subprocess.run([self.on, mode], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn("native_c: observer collides with compiled function", result.stderr)

    def test_poll(self):
        # Baseline f0a53fc8. TA, Maple DMA, callee, spin poll and interrupt
        # are T/M/C/P/I. A and B are interleaved legacy observers.
        traces = {"forward": "CPTMCPTMCPITCPTMCP",
                  "reverse": "CPMTCPMTCPITCPMTCP",
                  "mixed": "CPTAMBCABPTAMBCABPITABCABPTAMBCABP"}
        for mode, trace in traces.items():
            for exe in (self.off, self.on):
                with self.subTest(mode=mode, exe=exe):
                    result = subprocess.run([exe, mode], capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(result.stdout, trace + " vb=3 pads=3 irq=1\n")
                    if exe == self.on:
                        self.assertIn("hook_count 0, observer_count 0", result.stderr)
                    if mode == "mixed":
                        self.assertIn("observer_count 2", result.stderr)
                    else:
                        self.assertNotIn("registered", result.stderr)
