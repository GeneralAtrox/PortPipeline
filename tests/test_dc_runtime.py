"""Headless x86 checks of Dreamcast runtime entry points using the PVR probe compiler."""
import unittest

from test_dc_pvr import game_config, probe


@unittest.skipUnless(game_config.vcvars32(), "requires MSVC x86")
class RuntimeTests(unittest.TestCase):
    def test_rewind_clock(self):
        probe("port/runtime/dc_rewind_clock.c", "tests/test_dc_rewind_clock.c")

    def test_wide_right(self):
        probe("port/runtime/dc_wide_clip.c", "tests/test_dc_wide_clip.c")

    def test_rtc_date(self):
        config = ("#define PORT_CONSOLE_COUNTRY 0\n#define PORT_CONSOLE_LANGUAGE 1\n"
                  "#define PORT_CONSOLE_BROADCAST 0\n")
        probe("port/sdk/sy_sys.c", "tests/test_dc_rtc.c", headers={"port_config.h": config})
