"""Lightweight signature and differential kernel checks, no game data required."""
from pathlib import Path
import shutil
import tempfile
import unittest

import xb_nativise
import xb_xdk
from test_xb_leaf_abi import run_c

CRT = r"""
#include "xb_crt.h"
#include <stdio.h>
static u8 bytes[8192], reference[8192];
u8 *tc_base = bytes;
int xb_mem_readable(u32 a, u32 n) { return (u64)a + n <= sizeof bytes; }
f64 ppc_fmadd(f64 a, f64 c, f64 b) { return fma(a, c, b); }
#define REQUIRE(x) do { if (!(x)) { printf("failure %d\n", __LINE__); return 1; } } while (0)
int main(void)
{
    printf("TcArgs %zu bytes\n", sizeof(TcArgs));
    REQUIRE(!xb_crt_span(0xffffffffu, 2u));
    REQUIRE(!xb_crt_span(0xdfffffffu, 2u));
    REQUIRE(!xb_crt_span(0, 0));
    REQUIRE(!xb_crt_copy(100, 110, 30, 0));
    REQUIRE(!xb_crt_copy(100, 110, 30, 1));
    REQUIRE(!xb_crt_blocks(128, 256, 512));
    REQUIRE(!xb_crt_blocks(129, 512, 256));
    for (u32 i = 0; i < sizeof bytes; ++i) bytes[i] = (u8)(i * 227u + (i >> 6));
    for (u32 n = 1; n <= 1025; ++n) {
        u32 d = n & 15u, s = 2048 + ((n >> 4) & 15u);
        memcpy(reference, bytes, sizeof bytes);
        for (u32 i = 0; i < n; ++i) reference[d+i] = reference[s+i];
        REQUIRE(xb_crt_copy(d, s, n, 0));
        REQUIRE(!memcmp(bytes, reference, sizeof bytes));
        REQUIRE(xb_crt_compare(d, s, n) == 0);
        bytes[d+n-1] ^= 0xff;
        REQUIRE(xb_crt_compare(d, s, n) == (u64)bytes[d+n-1] - bytes[s+n-1]);
        memcpy(reference, bytes, sizeof bytes);
        for (u32 i = n; i; --i) reference[d+i+2] = reference[d+i-1];
        REQUIRE(xb_crt_copy(d+3, d, n, 1));
        REQUIRE(!memcmp(bytes, reference, sizeof bytes));
    }
    memcpy(reference, bytes, sizeof bytes);
    memcpy(reference + 4096, bytes, 896);
    REQUIRE(xb_crt_blocks(4096, 0, 1025) == 896);
    REQUIRE(!memcmp(bytes, reference, sizeof bytes));
    REQUIRE(xb_crt_madd(1.25, 2.0, -1.0) == 1.5);
    return 0;
}
"""


class Xdk(unittest.TestCase):
    def test_signatures(self):
        # fsqrt f1,f1 followed by blr, at two arbitrary aligned offsets.
        code = bytes.fromhex("fc20082c4e800020")
        pc = 0x1004
        for base in (pc, pc-4):
            match = xb_xdk.candidates(bytes(pc-base) + code, base, [pc])
            self.assertIn(pc, match)
        for i in range(len(code)):
            bad = bytearray(code)
            bad[i] ^= 1
            self.assertFalse(xb_xdk.candidates(bytes(bad), pc, [pc]))
        self.assertFalse(xb_xdk.candidates(code[:-1], pc, [pc]))
        self.assertFalse(xb_xdk.candidates(code, pc, [pc-4, pc+1]))
        text = "f64 fn_00001004(f64 arg_f1)\n{\n    return ppc_fsqrt(arg_f1);\n}\n\n"
        self.assertIn("return sqrt(", xb_xdk.apply(text, pc, match[pc]))
        changed = text.replace("arg_f1);", "-arg_f1);")
        self.assertEqual(xb_xdk.apply(changed, pc, match[pc]), changed)
        self.assertEqual(xb_xdk.apply(text, pc, None), text)

    def test_switch(self):
        enabled = xb_nativise.with_xdk((), "on")
        self.assertEqual(enabled, ("xdk_hle",))
        self.assertEqual(xb_nativise.parse_passes(",".join(enabled)), enabled)
        self.assertEqual(xb_nativise.with_xdk(enabled, "off"), ())
        self.assertNotIn("xdk_hle", xb_nativise.parse_passes("on"))

    @unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
    def test_crt(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "crt.c").write_text(CRT)
            run_c(folder, [folder / "crt.c"])


if __name__ == "__main__":
    unittest.main()
