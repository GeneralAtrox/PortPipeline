"""Compile the actual descriptor and host --version branch without booting a game."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
BASE = ROOT / "port/base"
XBOX = ROOT / "targets/xbox_x86/port"
GC = ROOT / "targets/gamecube_ppc/port"
sys.path[:0] = [str(path / "tools") for path in (GC, XBOX, BASE.parent)]
import gc_native_c
import xbp_native_c
import xbp_rate_cfg
import native_c_manifest as shared


def version_source(target, prefix, console, check):
    source = (target / f"runtime/console_{console}.c").read_text(encoding="utf-8")
    start = source.index("const PortConsole port_console =")
    descriptor = source[start:source.index(";", start) + 1]
    host = (BASE / "host_main.cpp").read_text(encoding="utf-8")
    start = host.index('if (has_flag(argc, argv, "--version"))')
    branch = host[start:host.index("}", start) + 1]
    return f"""#include <cstdio>
#include "rate_options.h"
#include "{prefix}_native_c.h"
const char {prefix}_game_name[] = "fixture";
const u32 *{prefix}_sim_rates(void) {{ static const u32 rates[] = {{60, 0}}; return rates; }}
{descriptor}
static bool has_flag(int argc, char **argv, const char *flag) {{
    return argc == 2 && !strcmp(argv[1], flag);
}}
int main(int argc, char **argv) {{
    {check}
    {branch}
    return 1;
}}
"""


class Contracts(unittest.TestCase):
    @unittest.skipUnless(sys.platform == "win32", "MSVC host test")
    def test_unlinked_gather(self):
        """A staged write must leave the same complete line and checkpoint tail as scalar stores."""
        from build_native import cl_step, vcvars64
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            source = out / "gather.c"
            source.write_text(r"""
#include "gc_gx_fifo.c"
#include <assert.h>
static u8 line[32];
volatile long long gc_mmio_writes;
u32 gc_mem_watch_word = 1;
int gx_submit_batch_enabled, gx_pack_on, g_fcap_on;
u32 gc_reg(u32 addr, int n) { (void)addr; (void)n; return 0; }
void gc_reg_set(u32 a, u32 v, int n) { (void)a; (void)v; (void)n; }
u8 *gc_ram(u32 a, u32 n) { assert(!a && n == 32); return line; }
const u8 *gc_ram_read(u32 a, u32 n) { (void)a; (void)n; return NULL; }
int gx_trace_on(void) { return 0; }
void port_log(const char *fmt, ...) { (void)fmt; }
void gx_state_report(void) {}
void gx_d3d_report(void) {}
void gx_pack_check_end(void) {}
void gx_pack_cmd(const u8 *p, u32 n) { (void)p; (void)n; }
void gx_pack_mem(const u8 *p, u32 n) { (void)p; (void)n; }
u32 gx_vertex_size(u32 vat) { (void)vat; return 0; }
void gx_cp_write(u32 a, u32 b) { (void)a; (void)b; }
void gx_bp_write(u32 v) { (void)v; }
void gx_load_indx(u32 a, u32 b) { (void)a; (void)b; }
void gx_xf_load(u32 a, const u8 *p, u32 n) { (void)a; (void)p; (void)n; }
void gx_draw(u32 a, u32 b, u32 c, const u8 *p, u32 n) { (void)a; (void)b; (void)c; (void)p; (void)n; }
int main(void)
{
    u8 bytes[64], expected[32], tail[32];
    for (u32 i = 0; i < 64; ++i) bytes[i] = (u8)(i * 17u);
    for (u32 at = 0; at < 32; ++at) {
        for (u32 n = 1; n <= 32; ++n) {
            for (int batch = 0; batch < 2; ++batch) {
                memset(line, 0, 32);
                memset(s_gather, 0, 32);
                s_gather_len = 0;
                s_bytes = 0;
                gc_mmio_writes = 0;
                for (u32 i = 0; i < at; ++i) gather(bytes[i], 1);
                u32 stores = n / 4 + (n % 4 + 1) / 2;
                if (batch) {
                    assert(gc_wgp_record(bytes + at, n, stores));
                    assert(gc_mmio_writes == stores && !memcmp(line, expected, 32) && !memcmp(s_gather, tail, 32));
                } else {
                    for (u32 i = at; i < at + n;) {
                        u32 left = at + n - i, k = left >= 4 ? 4 : left >= 2 ? 2 : 1;
                        gather(k == 4 ? be32(bytes + i) : k == 2 ? be16(bytes + i) : bytes[i], (int)k);
                        i += k;
                    }
                    memcpy(expected, line, 32);
                    memcpy(tail, s_gather, 32);
                }
                assert(s_gather_len == (at + n) % 32 && s_bytes == at + n);
                if (at + n >= 32) assert(!memcmp(line, bytes, 32));
                assert(!memcmp(s_gather, bytes + (at + n >= 32 ? 32 : 0), s_gather_len));
            }
        }
    }
    gc_wgp_link(1);
    assert(!gc_wgp_record(bytes, 4, 1));
    gc_wgp_link(0);
    gc_mem_watch_word = 0x0c008000u;
    assert(!gc_wgp_record(bytes, 4, 1));
    return 0;
}
""", encoding="utf-8")
            exe = out / "gather.exe"
            args = ["/nologo", "/W4", "/WX", "/O2", "/std:c11", "/utf-8", "/DGC_GPU_REPLAY",
                    "/DWIN32_LEAN_AND_MEAN", f"/I{BASE}", f"/I{GC / 'runtime'}", f"/I{GC.parent / 'runtime'}",
                    f"/Fo{out}/", f"/Fe{exe}", str(source)]
            ok, log = cl_step(vcvars64(), "gather", args, out, 60)
            self.assertTrue(ok, log)
            subprocess.run([exe], check=True, timeout=10)


    def test_rate_cfg(self):
        self.assertIn("60 or 144", "\n".join(xbp_rate_cfg.c_lines({"tick_rate": {"hz": 144}})))
        with self.assertRaises(SystemExit):
            xbp_rate_cfg.c_lines({"tick_rate": {"hz": 143}})

    def test_manifests(self):
        for kit, prefix, exc in [(gc_native_c, "gc", ValueError), (xbp_native_c, "xbp", SystemExit)]:
            with self.subTest(kit=prefix), tempfile.TemporaryDirectory() as d:
                root = Path(d)
                package = root / "native_c"
                package.mkdir()
                pc = 0x1000
                spec = {"functions": {"0x1000": "draw"}}
                manifest = package / "manifest.json"
                manifest.write_text(json.dumps(spec))
                unit = package / "draw.c"
                unit.write_text("void draw(void) {}\n")
                self.assertEqual(kit.NativeC(root, "off", None, None).digest, bytes(32))
                active = kit.NativeC(root, "on", None, None)
                self.assertEqual(active.digest, shared.digest(spec))
                self.assertIn("case 0x00001000u:", active.contract())
                with self.assertRaises(exc):
                    active.check_hooks([pc])
                active.declared_hooks([{"address": "1000", "enabled": False}])
                self.assertEqual(active.hook_count, 0)
                with self.assertRaisesRegex(exc, "collision"):
                    active.declared_hooks([{"address": "00001000"}])
                unit.write_text(f"#define ENTRY 0x1000u\n{prefix}_hook_add(1, ENTRY, fn, 0, 0, 0);")
                with self.assertRaisesRegex(exc, "collision"):
                    kit.NativeC(root, "on", None, None)
                unit.write_text(f"{prefix}_hook_add(1, 0x2000u, fn, 0, 0, 0);\npatch_code(0x3000, 1);")
                altered = kit.NativeC(root, "on", None, None)
                self.assertIn(r"hook_count: 1\npatch_count: 1", altered.contract())
                manifest.write_text('{"functions":{"1000":"one","00001000":"two"}}')
                with self.assertRaises(exc):
                    kit.NativeC(root, "on", None, None)

    @unittest.skipUnless(sys.platform == "win32", "MSVC host test")
    def test_version(self):
        from build_native import cl_step, vcvars64
        for kit, target, prefix, name in [(gc_native_c, GC, "gc", "gc"), (xbp_native_c, XBOX, "xbp", "xbox")]:
            with self.subTest(kit=prefix), tempfile.TemporaryDirectory() as d:
                out = Path(d)
                package = out / "native_c"
                package.mkdir()
                spec = {"functions": {"1000": "draw"}}
                (package / "manifest.json").write_text(json.dumps(spec))
                for mode, n in [("off", 0), ("on", 0), ("on", 1)]:
                    text = f"{prefix}_hook_add(1, 0x2000u, fn, 0, 0, 0);\npatch_code(0x3000, 1);" if n else ""
                    (package / "draw.c").write_text(text)
                    loader = kit.NativeC(out, mode, None, None)
                    loader.units(out, target / "runtime" if target == GC else [], {})
                    check = "if (port_console.native_c_digest) return 2;"
                    if mode == "on":
                        values = ",".join(map(str, shared.digest(spec)))
                        check = (f"const u8 expected[32] = {{{values}}}; "
                                 "if (memcmp(expected, port_console.native_c_digest, 32)) return 3; "
                                 f"if (!{prefix}_is_native(0x1000) || {prefix}_is_native(0x2000)) return 4;")
                    source = out / "version.cpp"
                    source.write_text(version_source(target, prefix, name, check), encoding="utf-8")
                    exe = out / "version.exe"
                    args = ["/nologo", "/W4", "/WX", "/O2", "/EHsc", "/std:c++20", "/utf-8", f"/I{BASE}",
                            f"/Fo{out}/", f"/Fe{exe}", str(source)]
                    ok, log = cl_step(vcvars64(), "version", args, out, 60)
                    self.assertTrue(ok, log)
                    rows = subprocess.check_output([exe, "--version"], text=True, timeout=10).splitlines()
                    self.assertEqual(rows[1:], [f"hook_count: {n}", f"patch_count: {n}"])
